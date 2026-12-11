/* A generic operation carrying profile structure is refused (issue #48: the
 * step-6 generic-structure gate was missing).
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound PAYLOAD_OPERATION_REQUESTs in, emitted messages out. Every
 * assertion is on what the core emits — stage, result, and which reports
 * ride with the answer — never on internal fields.
 *
 * Normative clauses: generic_payload.md § Processing Order step 6 — "For a
 * generic operation, `UNKNOWN_ACTION` when `profile_version`, `action_id`,
 * `property_id`, or `binding_id` is nonzero, and `INVALID_INPUT` when
 * `input_len` is nonzero" — and § Operations: "A generic operation needs
 * only PAYLOAD_INFO: operation names it, and the profile fields are zero."
 */
#include "pm_test_helpers.h"

static void pm_setup(void)
{
    static struct pm_config cfg_local;
    cfg_local = pm_config_bomb;
    payload_manager_init(&pm, &cfg_local);
}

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

/* One inbound request with the five generic-structure fields under the
 * test's control — the profile ids and version and the declared input — on
 * the shared key and target the other suites agree on, aimed at the current
 * Instance. A nonzero input_len carries "{}", two canonical bytes, so the
 * refusal reads the field and not leftover zeros. */
static void inject_structure_request(uint8_t operation, uint32_t request_id,
                                     uint16_t profile_version,
                                     uint16_t action_id, uint16_t property_id,
                                     uint16_t binding_id, uint8_t input_len,
                                     uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = pm.instance_epoch;
    req.request_id = request_id;
    req.session_id = 77;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = 1;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    req.profile_version = profile_version;
    req.action_id = action_id;
    req.property_id = property_id;
    req.binding_id = binding_id;
    req.input_len = input_len;
    if (input_len != 0) {
        memcpy(req.input, "{}", 2);
    }
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* The refusal on an ARM of the disarmed bomb Function: REJECTED + the named
 * result, and nothing executed — a status alone, with the Function still
 * DISARMED on the wire. */
static void expect_structure_refusal(uint32_t request_id,
                                     uint16_t profile_version,
                                     uint16_t action_id, uint16_t property_id,
                                     uint16_t binding_id, uint8_t input_len,
                                     uint16_t want_result)
{
    struct pm_emit out;
    pm_setup();

    inject_structure_request(PAYLOAD_OPERATION_ARM, request_id,
                             profile_version, action_id, property_id,
                             binding_id, input_len, 2000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, request_id, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == want_result);
    CHECK(s.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.requester_component_id == TEST_REQ_COMPONENT_ID);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 2001000ULL,
                          &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

/* ---- Each offending field on its own, each with the result step 6 names
 * for it.
 */
static void test_nonzero_action_id_refused_unknown_action(void)
{
    expect_structure_refusal(801, 0, 3, 0, 0, 0,
                             PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
}

static void test_nonzero_property_id_refused_unknown_action(void)
{
    expect_structure_refusal(802, 0, 0, 2, 0, 0,
                             PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
}

static void test_nonzero_binding_id_refused_unknown_action(void)
{
    expect_structure_refusal(803, 0, 0, 0, 1, 0,
                             PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
}

static void test_nonzero_profile_version_refused_unknown_action(void)
{
    expect_structure_refusal(804, 1, 0, 0, 0, 0,
                             PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
}

static void test_nonzero_input_len_refused_invalid_input(void)
{
    /* "{}" is two bytes, not zero: even the empty object is input a
     * generic operation does not carry. */
    expect_structure_refusal(805, 0, 0, 0, 0, 2,
                             PAYLOAD_OPERATION_RESULT_INVALID_INPUT);
}

/* The two halves of the generic answer in step 6's own order: an operation
 * offending both reads UNKNOWN_ACTION. */
static void test_ids_outrank_input_len(void)
{
    expect_structure_refusal(806, 0, 3, 0, 0, 2,
                             PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
}

/* ---- The gate fires where step 6 sits: below operator control (vacuous
 * here) and above the target half of step 6, step 7 and step 8. An unknown
 * Function and a stale epoch beside a nonzero action_id both read
 * UNKNOWN_ACTION, and the gate swallows neither the probe nor a stop:
 * operation NONE keeps its UNSUPPORTED whatever ids it carries, and a stop
 * — which § Stops excepts at steps 8 and 9, not at the shape check — is
 * refused like any other generic operation.
 */
static void test_gate_order_of_the_generic_shape_check(void)
{
    struct pm_emit out;
    pm_setup();

    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;

    /* A nonzero action_id at a Function that does not exist: shape first,
     * as the malformed PROFILE request's already does. */
    memset(&req, 0, sizeof(req));
    req.request_time_usec = 2000000ULL;
    req.instance_epoch = pm.instance_epoch;
    req.request_id = 811;
    req.session_id = 77;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = 9; /* no such Function */
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = PAYLOAD_OPERATION_ARM;
    req.action_id = 3;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 811, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    /* The same nonzero action_id under a stale epoch: step 6 before step 8. */
    memset(&req, 0, sizeof(req));
    req.request_time_usec = 2001000ULL;
    req.instance_epoch = 12; /* not current */
    req.request_id = 812;
    req.session_id = 77;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = 1;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = PAYLOAD_OPERATION_ARM;
    req.action_id = 3;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, 2001000ULL, &out);
    CHECK(find_status(&out, 812, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    /* The probe with a nonzero action_id: step 6 answers the operation half
     * first, so NONE keeps UNSUPPORTED. */
    memset(&req, 0, sizeof(req));
    req.request_time_usec = 2002000ULL;
    req.instance_epoch = pm.instance_epoch;
    req.request_id = 813;
    req.session_id = 77;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = 1;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.action_id = 3; /* operation stays NONE */
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, 2002000ULL, &out);
    CHECK(find_status(&out, 813, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);

    /* A stop carrying an id is refused too: § Stops excepts the stop at
     * steps 8 and 9, not at step 6. Nothing executed. */
    memset(&out, 0, sizeof(out));
    inject_structure_request(PAYLOAD_OPERATION_DISARM, 814, 0, 3, 0, 0, 0,
                             2003000ULL, &out);
    CHECK(find_status(&out, 814, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* ---- A well-formed generic operation — operation and target, profile
 * fields zero, no input — still runs: the gate refuses the structure, not
 * the operation.
 */
static void test_well_formed_generic_still_accepted(void)
{
    struct pm_emit out;
    pm_setup();

    inject_structure_request(PAYLOAD_OPERATION_ARM, 821, 0, 0, 0, 0, 0,
                             2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 821, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- The refusal is recorded like every other step 5-13 answer (§
 * Repeated Requests and Records): the repeat under the same key answers
 * the recorded refusal, not a re-run of the gate.
 */
static void test_repeat_of_refused_structure_answers_recorded_refusal(void)
{
    struct pm_emit out;
    pm_setup();

    inject_structure_request(PAYLOAD_OPERATION_ARM, 831, 0, 3, 0, 0, 0,
                             2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 831, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
    CHECK(s.result_time_usec == 2000000ULL);

    memset(&out, 0, sizeof(out));
    inject_structure_request(PAYLOAD_OPERATION_ARM, 831, 0, 3, 0, 0, 0,
                             2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 831, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
    CHECK(s.result_time_usec == 2000000ULL);
}

int main(void)
{
    test_nonzero_action_id_refused_unknown_action();
    test_nonzero_property_id_refused_unknown_action();
    test_nonzero_binding_id_refused_unknown_action();
    test_nonzero_profile_version_refused_unknown_action();
    test_nonzero_input_len_refused_invalid_input();
    test_ids_outrank_input_len();
    test_gate_order_of_the_generic_shape_check();
    test_well_formed_generic_still_accepted();
    test_repeat_of_refused_structure_answers_recorded_refusal();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
