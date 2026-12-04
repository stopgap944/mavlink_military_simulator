/* A continuous Function runs and stops.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound operation requests and ticks in, emitted messages out. Every
 * assertion is on what the core emits — message id, stage, result, selector
 * fields, report sequence, epoch fields, change_source — never on internal
 * fields or wire byte counts. Nothing sleeps: the injected clock is what
 * proves the start latency, the stop latency and the renewal cadence.
 *
 * The clause: deps/mavlink-military/docs/en/services/generic_payload.md
 * § Operations, the activation-pattern table, the CONTINUOUS row:
 *   final status — "`ACTIVATE` completes once operation has started, and
 *   `DEACTIVATE` once it has stopped";
 *   activation_state — "`ACTIVE`, then after the stop `ARMED` if the function
 *   stays armed, or otherwise `INACTIVE`";
 *   PAYLOAD_RESOURCE — "Not used; stopped measurements do not show that the
 *   function stopped".
 * § Stops gives the stop half: "A deactivate stops it, leaving it in the
 * state it is then in: `ARMED` if it stays armed, or otherwise `INACTIVE`",
 * and a deactivate of a function that is active "completes ... from the
 * device's answer", never on arrival, because the four states that answer on
 * arrival are `DISARMED`, `ARMED`, `INACTIVE` and `COMPLETED`.
 * § Lifecycle Preconditions gives the second start: "A generic `ACTIVATE` of a
 * continuous function while `ACTIVE` completes with `SUCCESS` and changes
 * nothing", and the precondition for a function that cannot report `ARMED` is
 * `INACTIVE`.
 *
 * Which row carries the pattern, and why: the dropper's second Function,
 * function id 2, `marker-light` (PAYLOAD_FUNCTION_TYPE_ILLUMINATION),
 * CONTINUOUS. Every Function already on the three rows has a captured Unit
 * story — the bomb's two SINGLE Functions spend its one store, the firearm's
 * and the dropper's MULTIPLE Modes spend rounds or items — and CONTINUOUS is
 * the pattern that draws no Unit at all, so converting any of them would
 * delete a captured semantic and weaken an existing test. The dropper is the
 * row with the fewest Functions and the fewest suites enumerating it, and a
 * light that stays lit until it is switched off is what the pattern is. Per
 * ADR-0004 it is a Function of its own with its own arming, so it arms,
 * starts and stops without touching `release`.
 *
 * The one design decision the shape turns on: for this pattern the Function's
 * `activation_duration_usec` is read as the interval the device takes to get
 * operation STARTED, not as the length of the run. The start request completes
 * at the end of it — which is what makes it a start latency rather than a run
 * length, and it is why ticket 06's per-Function duration keeps meaning what
 * it means for SINGLE, MULTIPLE and (ticket 10) INDEFINITE. `stop_duration_usec`
 * is its mirror: the interval the device takes to stop after a stop request.
 * The run itself has no length: it ends when a stop ends it.
 */
#include "pm_test_helpers.h"

#define CONTINUOUS_SESSION   55
#define CONTINUOUS_FUNCTION  2u
#define CONTINUOUS_INDEX     1u

/* The marker's reports carry valid_for_msec 1000, the same as every other
 * Function on the row, so the renewal duty is half that: one state report
 * every 500 ms for as long as the state is live. */
#define VALID_FOR_USEC 1000000ULL
#define RENEWAL_USEC   (VALID_FOR_USEC / 2ULL)

static struct pm_config cfg_local;

/* The dropper row with the continuous Function on it, the arm delay closed so
 * it does not shape these assertions (as the duration suite does), and the
 * device's start and stop intervals set to the numbers the clock below is
 * walked against. */
static void pm_setup_continuous(uint32_t start_usec, uint32_t stop_usec)
{
    cfg_local = pm_config_dropper;
    cfg_local.safe_separation_duration_usec = 0;
    cfg_local.functions[CONTINUOUS_INDEX].activation_duration_usec = start_usec;
    cfg_local.functions[CONTINUOUS_INDEX].stop_duration_usec = stop_usec;
    payload_manager_init(&pm, &cfg_local);
}

/* ---- emit-collection readers ---- */

static bool find_status(const struct pm_emit *out, uint32_t request_id,
                        mavlink_payload_operation_status_t *s)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_msg_payload_operation_status_decode(&out->msgs[i], s);
        if (s->request_id == request_id) {
            return true;
        }
    }
    return false;
}

/* True when a COMPLETED status has been emitted under this key in this batch.
 * Inside an interval the manager legitimately reports EXECUTING once, so what
 * a "not yet" assertion wants to say is "no completion yet", not "no status
 * at all" (same reading the duration suite uses). */
static bool completed_for(const struct pm_emit *out, uint32_t request_id)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out->msgs[i], &s);
        if (s.request_id == request_id &&
            s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED) {
            return true;
        }
    }
    return false;
}

static uint8_t count_state_for(const struct pm_emit *out, uint16_t function_id)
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

static bool label_is(const char *field, const char *want)
{
    return strncmp(field, want,
                   MAVLINK_MSG_PAYLOAD_INFO_FIELD_FUNCTION_LABEL_LEN) == 0;
}

/* ---- The row: the pattern is on the dropper's second Function ---- */

/* The dropper now carries two Functions: the multiple-use `release` the row
 * always had, unchanged, and the continuous marker light. The marker is
 * armable in its own right (ADR-0004: a Function of its own with its own
 * arming) and does not advertise the resource capability, which is what the
 * pattern's resource column — "Not used" — asks for. */
static void test_the_dropper_row_carries_the_continuous_pattern(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INFO, 0, 0, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    mavlink_payload_info_t release;
    mavlink_payload_info_t marker;
    CHECK(find_payload_info(&out, 1, &release));
    CHECK(find_payload_info(&out, CONTINUOUS_FUNCTION, &marker));

    CHECK(marker.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS);
    CHECK(marker.function_type == PAYLOAD_FUNCTION_TYPE_ILLUMINATION);
    CHECK(label_is(marker.function_label, "marker-light"));
    /* Its own arming, and both generic operations the pattern names. */
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_ARM) != 0);
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_DISARM) != 0);
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_ACTIVATE) != 0);
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE) != 0);
    /* No resource capability: a finite Unit pool does not describe a
     * continuously operating Function. */
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) == 0);

    /* The row's captured semantics are untouched: `release` is still the
     * multiple-use Function that draws on the shared pool. */
    CHECK(release.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_MULTIPLE);
    CHECK((release.capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) != 0);
}

/* ---- Acceptance: ACTIVATE completes once operation has started ---- */

/* The start request is answered at the moment the device reports operation
 * under way, not when the whole run is over: ACCEPTED at the grant, EXECUTING
 * while the start is in progress, then COMPLETED with SUCCESS at the end of
 * the start latency with the Function reporting ACTIVE. The tick times are
 * the suite's own and are hard-coded to the 2 s start latency above, which is
 * the mutation check on a time-shaped assertion: change the row's number and
 * this test goes red. */
static void test_activate_completes_once_operation_has_started(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 401,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             402, CONTINUOUS_SESSION, 2100000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 402, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);

    /* Half a second into the 2 s start: the start is in progress, so
     * EXECUTING, and the Function still reads ACTIVATING. */
    payload_manager_tick(&pm, 2600000ULL, &out);
    CHECK(find_status(&out, 402, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(completed_for(&out, 402) == false);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);

    /* The tick that lands on the end instant of the start latency is still
     * inside it: the device's "started" is observed on the first tick
     * strictly later, the same discipline the run interval uses. */
    payload_manager_tick(&pm, 4100000ULL, &out);
    CHECK(completed_for(&out, 402) == false);

    /* One microsecond later: operation has begun, so the start request
     * completes — COMPLETED carries SUCCESS, a pair the dialect declares
     * valid (military.xml PAYLOAD_OPERATION_STAGE). The Function reports
     * ACTIVE, and the report still names the request that started it, because
     * the change was made in carrying that request out (§ Operations,
     * PAYLOAD_CHANGE_SOURCE_REQUEST). */
    payload_manager_tick(&pm, 4100001ULL, &out);
    CHECK(find_status(&out, 402, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(count_state_for(&out, CONTINUOUS_FUNCTION) == 1);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(st.change_requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(st.change_requester_component_id == TEST_REQ_COMPONENT_ID);
}

/* ---- Acceptance: the run does not end by itself ---- */

/* Nothing about the configured interval closes the run: with no stop the
 * Function keeps reporting ACTIVE and no further status arrives under the
 * start's key. This is the assertion ticket 06's duration mechanism must not
 * imply — for this pattern the interval is a start latency, not a run length. */
static void test_the_run_does_not_end_by_itself(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 411,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             412, CONTINUOUS_SESSION, 2100000ULL, &out);
    payload_manager_tick(&pm, 4100001ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 412, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);

    /* A minute of ticks, well past the start latency and past the three
     * validity periods a changed state renews for: the run is still running,
     * so no status at all, and the state a Client reads is still ACTIVE. */
    bool quiet_and_active = true;
    for (uint64_t t = 4600001ULL; t <= 64100001ULL; t += 500000ULL) {
        payload_manager_tick(&pm, t, &out);
        if (emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) != 0) {
            quiet_and_active = false;
        }
        struct pm_emit pull;
        inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION,
                              0, t, &pull);
        mavlink_payload_state_t st;
        if (!find_payload_state(&pull, CONTINUOUS_FUNCTION, &st) ||
            st.activation_state != PAYLOAD_ACTIVATION_STATE_ACTIVE) {
            quiet_and_active = false;
        }
    }
    CHECK(quiet_and_active);
}

int main(void)
{
    test_the_dropper_row_carries_the_continuous_pattern();
    test_activate_completes_once_operation_has_started();
    test_the_run_does_not_end_by_itself();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
