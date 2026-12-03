/* Per-Function arming and the operation exchange.
 *
 * Seam: the payload manager core. Configuration and an injected clock in, an
 * inbound PAYLOAD_OPERATION_REQUEST or PAYLOAD_OPERATION_CANCEL in, emitted
 * messages out. Every assertion is on what the core emits and on the state a
 * client would read back, never on internal fields or wire byte counts.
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

/* A requester component id of 0 is invalid for an operation, so the test
 * client uses a nonzero one. The packet source equals the requester ids:
 * there is no gateway on the bench link. */
#define TEST_REQ_SYSTEM_ID    1
#define TEST_REQ_COMPONENT_ID 7

static struct payload_manager pm;

/* A two-Function payload whose command-detonate Function advertises only arm
 * and disarm, so a self-test against it is a generic operation the Function
 * does not advertise. */
static const struct pm_config cfg_arm_only = {
    .system_id = 2,
    .component_id = 190,
    .payload_id = 11,
    .payload_category = PAYLOAD_CATEGORY_EFFECTOR,
    .payload_label = "bomb",
    .resource_id = 1,
    .resource_capacity = 1,
    .function_count = 2,
    .functions = {
        {
            .function_id = 1,
            .function_type = PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_SINGLE,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM,
            .valid_for_msec = 1000,
            .function_label = "command-detonate",
        },
        {
            .function_id = 2,
            .function_type = PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_SINGLE,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM |
                                PAYLOAD_CAPABILITY_FLAGS_RESET,
            .valid_for_msec = 1000,
            .function_label = "proximity",
        },
    },
};

static void pm_setup(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
}

/* Emit-count and first-of-kind helpers over the emit collection. */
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

static const mavlink_message_t *emit_first(const struct pm_emit *out, uint32_t msgid)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            return &out->msgs[i];
        }
    }
    return NULL;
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

/* An operation request addressed at one Function of the active configuration.
 * The core does not validate epoch, descriptor or lifetime in this ticket, so
 * the request carries plausible values that are echoed back unchanged. */
static void inject_operation_request(uint8_t operation, uint16_t function_id,
                                     uint32_t request_id, uint32_t session_id,
                                     uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = 1;
    req.request_id = request_id;
    req.session_id = session_id;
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

static void inject_cancel(uint16_t function_id, uint32_t request_id,
                          uint32_t session_id, uint64_t cancel_time_usec,
                          uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_cancel_t c;
    memset(&c, 0, sizeof(c));
    c.request_time_usec = cancel_time_usec;
    c.request_id = request_id;
    c.session_id = session_id;
    c.valid_for_msec = 1000;
    c.payload_id = pm.cfg->payload_id;
    c.function_id = function_id;
    c.target_system = pm.cfg->system_id;
    c.target_component = pm.cfg->component_id;
    c.requester_system_id = TEST_REQ_SYSTEM_ID;
    c.requester_component_id = TEST_REQ_COMPONENT_ID;
    c.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    mavlink_msg_payload_operation_cancel_encode(TEST_REQ_SYSTEM_ID,
                                                TEST_REQ_COMPONENT_ID, &msg, &c);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static void inject_request_state(uint16_t function_id, uint64_t now_usec,
                                 struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  MAVLINK_MSG_ID_PAYLOAD_STATE,
                                  0.0f, (float)function_id,
                                  0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* Acceptance: an arm addressed to one Function changes only that Function. */
static void test_arm_changes_only_the_addressed_function(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 101, 55, 2000000ULL, &out);

    /* The change is reported, and only for the Function addressed. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 1);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    mavlink_payload_state_t other;
    CHECK(!find_payload_state(&out, 2, &other));

    /* Reading the other Function back still shows it disarmed. */
    inject_request_state(2, 2100000ULL, &out);
    CHECK(find_payload_state(&out, 2, &other));
    CHECK(other.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

/* Acceptance: each Function reports its own ladder position; no payload-level
 * or mirrored arming state. */
static void test_each_function_reports_its_own_ladder_position(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 111, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 112, 55, 2000001ULL, &out);

    /* Arm only one of two armed Functions; they do not move together. */
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 2, 113, 55, 2000002ULL, &out);

    inject_request_state(1, 2100000ULL, &out);
    mavlink_payload_state_t s1;
    CHECK(find_payload_state(&out, 1, &s1));
    CHECK(s1.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    inject_request_state(2, 2200000ULL, &out);
    mavlink_payload_state_t s2;
    CHECK(find_payload_state(&out, 2, &s2));
    CHECK(s2.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

/* Acceptance: changing which Function an operator input drives produces no
 * outbound message and never disarms. */
static void test_selecting_a_different_function_emits_nothing(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 121, 55, 2000000ULL, &out);
    CHECK(find_payload_state(&out, 1, &(mavlink_payload_state_t){0}));

    /* Move the operator input to drive the other Mode: nothing goes out.
     * The selection takes no emit collection — it has nothing to put in
     * one — so the proof is on the wire: the next tick at the same instant
     * carries no state report for the move. */
    payload_manager_select_function(&pm, 2);
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    /* And the arm that was already in place is undisturbed. */
    inject_request_state(1, 2100000ULL, &out);
    mavlink_payload_state_t s1;
    CHECK(find_payload_state(&out, 1, &s1));
    CHECK(s1.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* Acceptance: an activation against a disarmed Function is refused with a
 * wrong-state result, answered with a status not a command ack. */
static void test_activate_while_disarmed_is_wrong_state(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 131, 55, 2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 0);
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS), &s);
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);
    CHECK(s.operation == PAYLOAD_OPERATION_ACTIVATE);
    /* Refusal changes nothing, so no state report is emitted. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* Acceptance: a repeated request on the same key is answered as a duplicate
 * and does not re-run the operation. */
static void test_duplicate_request_is_answered_as_duplicate(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 141, 55, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 1);

    /* Same requester, session and request key resent on a lossy link. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 141, 55, 2000050ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS), &s);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE);
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN);
    /* The duplicate does not re-run the operation: no new state report. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(s.request_id == 141 && s.session_id == 55);
}

/* Acceptance: an already-satisfied arm under a fresh key is accepted, not
 * reported as a duplicate. */
static void test_already_satisfied_arm_under_fresh_key_is_accepted(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 151, 55, 2000000ULL, &out);

    /* Fresh request key, same operation, Function already armed. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 152, 55, 2000100ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS), &s);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.result != PAYLOAD_OPERATION_RESULT_DUPLICATE);
    CHECK(s.request_id == 152);
}

/* Acceptance: a cancellation is accepted and answered. */
static void test_cancellation_is_answered(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 161, 55, 2000000ULL, &out);

    inject_cancel(1, 161, 55, 2500000ULL, 2600000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 0);
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS), &s);
    /* The answer names the cancel it answers and echoes the target's keys. */
    CHECK(s.cancel_time_usec == 2500000ULL);
    CHECK(s.request_id == 161 && s.session_id == 55);
    CHECK(s.function_id == 1);
}

/* Acceptance: an operation request is answered with a status echoing the
 * correlation keys, never with a command acknowledgement. */
static void test_operation_status_echoes_correlation_keys(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 171, 88, 2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 0);
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS), &s);

    /* Correlation keys copied from the request. */
    CHECK(s.request_id == 171);
    CHECK(s.session_id == 88);
    CHECK(s.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.requester_component_id == TEST_REQ_COMPONENT_ID);
    CHECK(s.operation == PAYLOAD_OPERATION_ARM);
    CHECK(s.payload_id == pm_config_bomb.payload_id);
    CHECK(s.function_id == 1);
    CHECK(s.descriptor_revision == 3);
    CHECK(s.requested_instance_epoch == 1);
    /* The responder is this manager; the next hop is the packet source. */
    CHECK(s.responder_system_id == pm_config_bomb.system_id);
    CHECK(s.responder_component_id == pm_config_bomb.component_id);
    CHECK(s.target_system == TEST_REQ_SYSTEM_ID);
    CHECK(s.target_component == TEST_REQ_COMPONENT_ID);
    CHECK(s.time_basis == PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC);
    /* Accepted synchronously. */
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* Acceptance: a generic operation the addressed Function does not advertise
 * is answered unsupported. */
static void test_unadvertised_operation_is_unsupported(void)
{
    struct pm_emit out;
    payload_manager_init(&pm, &cfg_arm_only);

    /* Function 1 advertises only arm and disarm; a self-test is not offered. */
    inject_operation_request(PAYLOAD_OPERATION_RUN_SELF_TEST, 1, 181, 55, 2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS), &s);
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* Acceptance: a probe — a request with no operation — is in the accepted
 * generic set. There is no operation to require a capability for, so it is
 * answered rather than rejected, and the answer carries the current Instance
 * in the status' epoch fields so a client can learn the epoch. */
static void test_probe_answers_the_current_instance(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_NONE, 1, 195, 55, 2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS), &s);
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.operation == PAYLOAD_OPERATION_NONE);
    CHECK(s.current_instance_epoch == pm.instance_epoch);
    CHECK(s.request_id == 195);
    /* The probe reads and changes nothing: no state report rides with it. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* Acceptance: where the two Functions differ, the heartbeat mirror follows the
 * documented rule (most advanced activation state across Functions). */
static void test_heartbeat_mirror_follows_most_advanced_function(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 191, 55, 2000000ULL, &out);

    payload_manager_tick(&pm, 1000000, &out);
    mavlink_heartbeat_t hb;
    mavlink_msg_heartbeat_decode(emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT), &hb);
    /* command-detonate is armed, proximity disarmed; mirror shows armed. */
    CHECK(hb.custom_mode == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* Acceptance: "most advanced" is ladder position, not codeword number. The
 * codewords do not rise with the ladder — ACTIVE is 90 while INACTIVE is 102
 * and DEACTIVATING is 105 — so a numeric maximum is not a ladder order. The
 * run completes in one tick, so arming, active and deactivating are not
 * reachable through the seam (contract §15); these cases place the Function
 * states directly as setup and assert only on what the heartbeat carries. */
static void test_heartbeat_mirror_orders_on_ladder_not_codeword(void)
{
    struct pm_emit out;
    pm_setup();

    /* One Function active, the other deactivating: the numeric maximum would
     * show 105, the ladder shows ACTIVE above it. */
    pm.functions[0].activation_state = PAYLOAD_ACTIVATION_STATE_ACTIVE;
    pm.functions[1].activation_state = PAYLOAD_ACTIVATION_STATE_DEACTIVATING;
    payload_manager_tick(&pm, 1000000, &out);
    mavlink_heartbeat_t hb;
    mavlink_msg_heartbeat_decode(emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT), &hb);
    CHECK(hb.custom_mode == PAYLOAD_ACTIVATION_STATE_ACTIVE);

    /* A resting inactive Function must not outrank an active one either. */
    pm.functions[1].activation_state = PAYLOAD_ACTIVATION_STATE_INACTIVE;
    payload_manager_tick(&pm, 2000000, &out);
    mavlink_msg_heartbeat_decode(emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT), &hb);
    CHECK(hb.custom_mode == PAYLOAD_ACTIVATION_STATE_ACTIVE);

    /* Completion stays the top of the ladder. */
    pm.functions[1].activation_state = PAYLOAD_ACTIVATION_STATE_COMPLETED;
    payload_manager_tick(&pm, 3000000, &out);
    mavlink_msg_heartbeat_decode(emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT), &hb);
    CHECK(hb.custom_mode == PAYLOAD_ACTIVATION_STATE_COMPLETED);
}

int main(void)
{
    test_arm_changes_only_the_addressed_function();
    test_each_function_reports_its_own_ladder_position();
    test_selecting_a_different_function_emits_nothing();
    test_activate_while_disarmed_is_wrong_state();
    test_duplicate_request_is_answered_as_duplicate();
    test_already_satisfied_arm_under_fresh_key_is_accepted();
    test_cancellation_is_answered();
    test_operation_status_echoes_correlation_keys();
    test_unadvertised_operation_is_unsupported();
    test_probe_answers_the_current_instance();
    test_heartbeat_mirror_follows_most_advanced_function();
    test_heartbeat_mirror_orders_on_ladder_not_codeword();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
