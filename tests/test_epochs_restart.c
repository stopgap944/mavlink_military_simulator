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
#define TEST_REQ_COMPONENT_ID 0

static struct payload_manager pm;
static struct pm_emit out;

/* Persistence shim for the board's non-volatile storage. It outlives every
 * simulated restart the way the settings partition on the board's QSPI NOR
 * outlives a power cycle: the test boots a fresh manager from what this
 * store holds, and the core writes what it wants kept back through the hook.
 */
struct fake_storage {
    uint64_t instance_epoch; /* 0 = nothing stored yet */
    unsigned int write_count;
};

static struct fake_storage store;

static bool shim_persist_instance_epoch(uint64_t epoch)
{
    store.instance_epoch = epoch;
    store.write_count++;
    return true;
}

/* A device boot, as the board does it: read the persisted epoch from
 * non-volatile storage, hand it to the core as configuration, and let the
 * core raise the instance epoch and ask the board to persist it. */
static struct pm_config active_cfg;

static void device_boot(void)
{
    active_cfg = pm_config_bomb;
    active_cfg.persisted_instance_epoch = store.instance_epoch;
    active_cfg.persist_instance_epoch = shim_persist_instance_epoch;
    payload_manager_init(&pm, &active_cfg);
}

static void inject_request_message(uint32_t message_id, uint64_t now_usec)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  (float)message_id, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, &out);
}

static uint8_t emit_count(uint32_t msgid)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid == msgid) {
            n++;
        }
    }
    return n;
}

static const mavlink_message_t *emit_first(uint32_t msgid)
{
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid == msgid) {
            return &out.msgs[i];
        }
    }
    return NULL;
}

/* MAV_CMD_SET_MESSAGE_INTERVAL from the Client: parameter 1 message id,
 * parameter 2 interval, then the selectors, 0 = wildcard. */
static void inject_set_interval(uint32_t message_id, float interval_usec,
                                uint64_t now_usec)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  MAV_CMD_SET_MESSAGE_INTERVAL, 0,
                                  (float)message_id, interval_usec,
                                  0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, &out);
}

/* An operation request addressed at one Function, carrying the instance
 * epoch the Client believes it is talking to. */
static void inject_operation_request(uint8_t operation, uint16_t function_id,
                                     uint64_t instance_epoch,
                                     uint32_t request_id, uint64_t now_usec)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = instance_epoch;
    req.request_id = request_id;
    req.valid_for_msec = 1000;
    req.payload_id = pm_config_bomb.payload_id;
    req.function_id = function_id;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm_config_bomb.system_id;
    req.target_component = pm_config_bomb.component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID, &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, &out);
}

static mavlink_command_ack_t ack_of(void)
{
    mavlink_command_ack_t ack;
    memset(&ack, 0, sizeof(ack));
    const mavlink_message_t *m = emit_first(MAVLINK_MSG_ID_COMMAND_ACK);
    if (m != NULL) {
        mavlink_msg_command_ack_decode(m, &ack);
    }
    return ack;
}

/* The first state report for one Function in the collected emit. */
static mavlink_payload_state_t first_state_for(uint16_t function_id)
{
    mavlink_payload_state_t st;
    memset(&st, 0, sizeof(st));
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_msg_payload_state_decode(&out.msgs[i], &st);
        if (st.function_id == function_id) {
            return st;
        }
    }
    return st;
}

/* Cycle 1: the first boot starts the instance epoch above every value an
 * empty storage ever held, persists it at boot — before any report leaves
 * the seam — and stamps it on the reports the Client reads. */
static void test_first_boot_starts_at_epoch_one_and_persists_it(void)
{
    memset(&store, 0, sizeof(store));
    device_boot();

    /* Written during init, before any report is emitted: the next boot —
     * power cycle included — can only move forward from here. */
    CHECK(store.instance_epoch == 1);
    CHECK(store.write_count == 1);

    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_STATE, 1000000ULL);
    CHECK(emit_count(MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
    mavlink_payload_state_t st;
    mavlink_msg_payload_state_decode(emit_first(MAVLINK_MSG_ID_PAYLOAD_STATE), &st);
    CHECK(st.instance_epoch == 1);

    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_INFO, 1100000ULL);
    mavlink_payload_info_t info;
    mavlink_msg_payload_info_decode(emit_first(MAVLINK_MSG_ID_PAYLOAD_INFO), &info);
    CHECK(info.instance_epoch == 1);
}

/* Every restart — a power cycle included, since the shimmed store outlives
 * the manager the way the settings partition outlives the device — issues an
 * instance epoch greater than every value seen before, and the reports carry
 * exactly what storage holds. */
static void test_instance_epoch_grows_monotonically_across_restarts(void)
{
    memset(&store, 0, sizeof(store));

    uint64_t highest_seen = 0;
    bool monotonic = true;
    bool reports_match_storage = true;
    for (unsigned int boot = 0; boot < 5; boot++) {
        device_boot();
        inject_request_message(MAVLINK_MSG_ID_PAYLOAD_STATE, 1000000ULL);
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(emit_first(MAVLINK_MSG_ID_PAYLOAD_STATE), &st);
        if (st.instance_epoch <= highest_seen) {
            monotonic = false;
        }
        if (store.instance_epoch != st.instance_epoch) {
            reports_match_storage = false;
        }
        highest_seen = st.instance_epoch;
    }
    CHECK(monotonic);
    CHECK(reports_match_storage);
    CHECK(highest_seen == 5);
    CHECK(store.write_count == 5);
}

/* Cycle 3: restarting the device-side Instance only — the mode the
 * configuration option selects so scripted runs stay cheap — raises the
 * instance epoch and asks the board to persist it, while the manager epoch
 * stays put and the Client's installed stream rule keeps streaming. */
static void test_instance_only_restart_raises_instance_epoch_and_keeps_the_rest(void)
{
    memset(&store, 0, sizeof(store));
    device_boot();

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f, 2000000ULL);
    CHECK(ack_of().result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 2250000ULL, &out);
    mavlink_payload_state_t before = first_state_for(1);
    CHECK(before.function_id == 1);
    CHECK(before.instance_epoch == 1);

    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, 2300000ULL);
    mavlink_payload_catalogue_status_t cs_before;
    mavlink_msg_payload_catalogue_status_decode(
        emit_first(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS), &cs_before);
    CHECK(cs_before.manager_epoch == 1);

    payload_manager_restart_instance(&pm, 3000000ULL, &out);
    CHECK(out.count == 0); /* startup reports are the renewal duty's */
    CHECK(store.instance_epoch == 2);

    /* The rule survived: the next scheduled tick still reports — under the
     * new Instance, whose report count starts fresh. */
    payload_manager_tick(&pm, 3250000ULL, &out);
    mavlink_payload_state_t after = first_state_for(1);
    CHECK(after.function_id == 1);
    CHECK(after.instance_epoch == 2);
    CHECK(after.report_sequence == 1);

    /* The manager epoch is unchanged, so the Client can tell its installed
     * rules are still there and needs no reinstall. */
    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, 3300000ULL);
    mavlink_payload_catalogue_status_t cs_after;
    mavlink_msg_payload_catalogue_status_decode(
        emit_first(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS), &cs_after);
    CHECK(cs_after.manager_epoch == cs_before.manager_epoch);
}

/* The restarted Instance boots its Functions disarmed and counts reports
 * fresh: what comes out after the restart belongs to the new epoch alone. */
static void test_instance_only_restart_boots_functions_disarmed(void)
{
    memset(&store, 0, sizeof(store));
    device_boot();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 1, 10, 1000000ULL);
    mavlink_payload_state_t armed = first_state_for(1);
    CHECK(armed.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(armed.instance_epoch == 1);

    payload_manager_restart_instance(&pm, 2000000ULL, &out);

    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_STATE, 2100000ULL);
    mavlink_payload_state_t rebooted = first_state_for(1);
    CHECK(rebooted.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(rebooted.instance_epoch == 2);
    CHECK(rebooted.report_sequence == 1);
}

/* Every PAYLOAD_STATE in the collected emit carries the given instance epoch,
 * and at least one PAYLOAD_STATE is there. */
static bool all_states_carry_epoch(uint64_t epoch)
{
    bool any = false;
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(&out.msgs[i], &st);
        if (st.instance_epoch != epoch) {
            return false;
        }
        any = true;
    }
    return any;
}

/* Cycle 4: the default restart is the real device reboot. The board re-reads
 * the persisted epoch and initialises the core afresh: the manager epoch
 * moves on and the Client sees it in catalogue status, the installed stream
 * rules are gone, and reinstalling them streams again under the new epochs. */
static void test_device_restart_moves_manager_epoch_and_discards_rules(void)
{
    memset(&store, 0, sizeof(store));
    device_boot();

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f, 1000000ULL);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);

    /* The board restarts and initialises from what storage kept. */
    device_boot();
    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, 2000000ULL);
    mavlink_payload_catalogue_status_t cs;
    mavlink_msg_payload_catalogue_status_decode(
        emit_first(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS), &cs);
    CHECK(cs.manager_epoch == 2);

    /* The old rules did not survive: the old cadence falls silent. */
    payload_manager_tick(&pm, 2250000ULL, &out);
    CHECK(emit_count(MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count(MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    /* Reinstall after noticing the manager epoch change: the stream is back,
     * under the new instance epoch. */
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f, 2500000ULL);
    CHECK(ack_of().result == MAV_RESULT_ACCEPTED);
    payload_manager_tick(&pm, 2750000ULL, &out);
    mavlink_payload_state_t st = first_state_for(1);
    CHECK(st.function_id == 1);
    CHECK(st.instance_epoch == 2);
}

/* Reports from before a restart and after it never share an instance epoch:
 * everything emitted after the restart belongs to the new Instance, and an
 * operation request still naming the old epoch is answered with the old
 * epoch echoed against the current one. */
static void test_reports_before_and_after_a_restart_never_mix_under_one_epoch(void)
{
    memset(&store, 0, sizeof(store));
    device_boot();

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f, 1000000ULL);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(all_states_carry_epoch(1));

    device_boot();
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f, 2000000ULL);
    payload_manager_tick(&pm, 2250000ULL, &out);
    CHECK(all_states_carry_epoch(2));

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, /*still believing*/ 1,
                             42, 2300000ULL);
    mavlink_payload_operation_status_t s;
    memset(&s, 0, sizeof(s));
    mavlink_msg_payload_operation_status_decode(
        emit_first(MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS), &s);
    CHECK(s.requested_instance_epoch == 1);
    CHECK(s.current_instance_epoch == 2);
}

int main(void)
{
    test_first_boot_starts_at_epoch_one_and_persists_it();
    test_instance_epoch_grows_monotonically_across_restarts();
    test_instance_only_restart_raises_instance_epoch_and_keeps_the_rest();
    test_instance_only_restart_boots_functions_disarmed();
    test_device_restart_moves_manager_epoch_and_discards_rules();
    test_reports_before_and_after_a_restart_never_mix_under_one_epoch();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
