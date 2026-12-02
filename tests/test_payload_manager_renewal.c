/* The renewal duty: an armed Function keeps refreshing its state report, and
 * a Function that has just left that live condition keeps refreshing the new
 * state long enough for a Client briefly out of step to catch it.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * operation requests and ticks in, emitted messages out. Every assertion is
 * on what the core emits, never on internal fields or wire byte counts. The
 * injected clock proves the half-validity cadence and the three-period tail
 * without waiting in real time.
 */
#include <stdio.h>
#include <string.h>

#include "payload_manager.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (cond) { \
        printf("PASS: %s\n", #cond); \
    } else { \
        printf("FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
        g_failures++; \
    } \
} while (0)

#define TEST_REQ_SYSTEM_ID    1
#define TEST_REQ_COMPONENT_ID 7

/* The bomb's Functions report valid_for_msec = 1000, so the renewal duty is
 * half that: one state report every 500 ms while live. The tail after leaving
 * a live condition lasts three validity periods: 3000 ms. */
#define VALID_FOR_USEC     1000000ULL
#define RENEWAL_USEC       (VALID_FOR_USEC / 2ULL)
#define TAIL_USEC          (VALID_FOR_USEC * 3ULL)

static struct payload_manager pm;

static void pm_setup(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
}

static void inject_operation_request(uint8_t operation, uint16_t function_id,
                                     uint32_t request_id, uint64_t now_usec,
                                     struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = 1;
    req.request_id = request_id;
    req.session_id = 55;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = function_id;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID, &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* Count emitted messages of one kind. */
static uint8_t emit_count(const struct pm_emit *out, uint32_t msgid)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            n++;
        }
    }
    return n;
}

#define emit_count_heartbeat(out) emit_count((out), MAVLINK_MSG_ID_HEARTBEAT)

/* Count emitted PAYLOAD_STATE reports for one Function. */
static uint8_t emit_count_state_for_function(const struct pm_emit *out,
                                             uint16_t function_id)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(&out->msgs[i], &st);
        if (st.function_id == function_id) {
            n++;
        }
    }
    return n;
}

static bool find_payload_state(const struct pm_emit *out, uint16_t function_id,
                               mavlink_payload_state_t *st)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_msg_payload_state_decode(&out->msgs[i], st);
        if (st->function_id == function_id) {
            return true;
        }
    }
    return false;
}

/* A Function in a live state renews its state report at no more than half
 * the validity period it last reported, on the injected clock. */
static void test_armed_function_renews_at_half_the_validity_period(void)
{
    struct pm_emit out;
    pm_setup();

    /* The arm is the change-driven report: the first observation of the
     * armed state, stamped with the validity period the renewal then halves. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 301, 2000000ULL, &out);
    mavlink_payload_state_t change;
    CHECK(find_payload_state(&out, 1, &change));
    CHECK(change.valid_for_msec == 1000);

    payload_manager_tick(&pm, 2499999ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);

    payload_manager_tick(&pm, 2000000ULL + RENEWAL_USEC, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    mavlink_payload_state_t renewal;
    CHECK(find_payload_state(&out, 1, &renewal));
    CHECK(renewal.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(renewal.observation_time_usec == 2000000ULL + RENEWAL_USEC);
    CHECK(renewal.report_sequence == change.report_sequence + 1);

    payload_manager_tick(&pm, 2000000ULL + 2 * RENEWAL_USEC - 1, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);

    payload_manager_tick(&pm, 2000000ULL + 2 * RENEWAL_USEC, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
}

/* A Function that leaves the live condition keeps renewing the NEW state for
 * three validity periods, then goes quiet, so a client briefly out of step
 * still catches the change. */
static void test_leaving_live_state_renews_new_state_for_three_periods(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 311, 2000000ULL, &out);
    /* Disarm: the change report is the first observation of the new state,
     * and the tail runs from here. */
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 1, 312, 3000000ULL, &out);
    mavlink_payload_state_t change;
    CHECK(find_payload_state(&out, 1, &change));
    CHECK(change.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);

    /* The whole tail window keeps refreshing the disarmed state, at the same
     * half-validity cadence, last report landing at three validity periods
     * after the change. */
    bool renews_across_tail = true;
    for (uint64_t t = 3000000ULL + RENEWAL_USEC; t <= 3000000ULL + TAIL_USEC;
         t += RENEWAL_USEC) {
        payload_manager_tick(&pm, t, &out);
        mavlink_payload_state_t st;
        if (emit_count_state_for_function(&out, 1) != 1 ||
            !find_payload_state(&out, 1, &st) ||
            st.activation_state != PAYLOAD_ACTIVATION_STATE_DISARMED) {
            renews_across_tail = false;
        }
    }
    CHECK(renews_across_tail);

    /* Past the tail it is quiet: no renewal, until a request or rule asks. */
    payload_manager_tick(&pm, 3000000ULL + TAIL_USEC + RENEWAL_USEC, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);
    payload_manager_tick(&pm, 3000000ULL + TAIL_USEC + 2 * RENEWAL_USEC, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);
}

/* Re-entering a live state inside the tail renews on without a deadline. */
static void test_rearming_during_the_tail_keeps_renewing(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 321, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 1, 322, 3000000ULL, &out);
    /* Live again well inside the three-period window. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 323, 4000000ULL, &out);

    /* Past where the tail would have ended: still refreshing, now armed. */
    payload_manager_tick(&pm, 3000000ULL + TAIL_USEC + RENEWAL_USEC, &out);
    mavlink_payload_state_t st;
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* A Function that was never live has no renewal duty at all: the unsolicited
 * intervals default to zero, so startup, change and renewal are the only
 * unsolicited traffic, and a disarmed boot stays quiet. */
static void test_disarmed_at_boot_stays_quiet(void)
{
    struct pm_emit out;
    pm_setup();

    bool quiet = true;
    for (uint64_t t = 1000000ULL; t <= 6000000ULL; t += RENEWAL_USEC) {
        payload_manager_tick(&pm, t, &out);
        if (emit_count_state_for_function(&out, 1) != 0 ||
            emit_count_state_for_function(&out, 2) != 0 ||
            out.count != emit_count_heartbeat(&out)) {
            quiet = false;
        }
    }
    CHECK(quiet);
}

int main(void)
{
    test_armed_function_renews_at_half_the_validity_period();
    test_leaving_live_state_renews_new_state_for_three_periods();
    test_rearming_during_the_tail_keeps_renewing();
    test_disarmed_at_boot_stays_quiet();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
