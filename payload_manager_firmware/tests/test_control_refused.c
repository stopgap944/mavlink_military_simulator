/* Operator control is applied at step 5 (NOT_IN_CONTROL).
 *
 * Seam: the payload manager core. Configuration, an injected clock and inbound
 * frames in, emitted messages out. Every assertion is on what the core emits —
 * the stage and result of the answer to a PAYLOAD_OPERATION_REQUEST, and
 * whether a refused request changed any state — never on internal fields.
 *
 * CONTROL_STATUS (id 512) is a development.xml message, outside the generated
 * military dialect, so this suite builds its frames by hand: a payload of
 * flags at 0 (the SYSTEM_MANAGER bit at 0x01), gcs_main at 1, and ten
 * gcs_secondary system ids at 2.
 *
 * Normative clauses: generic_payload.md § Processing Order step 5 —
 * "`NOT_IN_CONTROL` when Operator Control does not let it request the
 * operation" — and § Operator Control: the protocol is applied "once the
 * system manager's CONTROL_STATUS ... arrives"; "a request from another system
 * that the protocol does not let control the Payload Manager ... is rejected
 * with NOT_IN_CONTROL"; "while gcs_main is 0, no GCS is in control, and only
 * stops, cancels, and property reads are accepted"; a request from "a
 * component of the Payload Manager's own system ... is never rejected for
 * control"; and in multi-owner mode "only gcs_main may perform special
 * controlled operations: a generic ARM or ACTIVATE ... and a disarm or
 * deactivate of a protective function."
 */
#include "pm_test_helpers.h"

#define CONTROL_STATUS_MSGID 512
#define CONTROL_STATUS_LEN   12
#define CONTROL_STATUS_SYSTEM_MANAGER 0x01

/* A third system, neither the Client (system 1) nor the manager (system 2), to
 * name as a controlling GCS. */
#define OTHER_SYSTEM_ID 3
#define MANAGER_SYSTEM_ID 2

static struct pm_config cfg_local;

static void pm_setup(void)
{
    cfg_local = pm_config_bomb;
    payload_manager_init(&pm, &cfg_local);
}

/* The bomb with Function 2 (proximity) advertised PROTECTIVE, so its DISARM is
 * a protective stop rather than a generic one. No shipped row sets this, so the
 * suite sets it on its own copy of the table. */
static void pm_setup_protective(void)
{
    cfg_local = pm_config_bomb;
    cfg_local.functions[1].capability_flags |= PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE;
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

/* A system-manager CONTROL_STATUS naming gcs_main and one secondary. The
 * manager decodes it from the raw payload, so the frame is built field by
 * field; only the SYSTEM_MANAGER status steers the manager. */
static void inject_control_status(uint8_t gcs_main, uint8_t secondary0,
                                  struct pm_emit *out)
{
    mavlink_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.msgid = CONTROL_STATUS_MSGID;
    msg.len = CONTROL_STATUS_LEN;
    uint8_t *pl = (uint8_t *)&msg.payload64[0];
    pl[0] = CONTROL_STATUS_SYSTEM_MANAGER;
    pl[1] = gcs_main;
    pl[2] = secondary0;
    payload_manager_handle_message(&pm, &msg, 1000000ULL, out);
}

/* An operation request from an arbitrary requester system, packet source and
 * requester ids equal, at the live Instance epoch. The shared injectors pin the
 * requester to system 1; the manager's-own-system case needs system 2. */
static void request_from(uint8_t sysid, uint8_t operation, uint16_t function_id,
                         uint32_t request_id, uint64_t now_usec,
                         struct pm_emit *out)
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
    req.function_id = function_id;
    req.requester_system_id = sysid;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(sysid, TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* ---- The permissive default: with no CONTROL_STATUS received the manager
 * applies no control and never refuses, so a bench that sends none is
 * unaffected — this is the regression the existing suites guard too.
 */
static void test_no_control_status_proceeds(void)
{
    struct pm_emit out;
    pm_setup();

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 701, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 701, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.result != PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- A system-manager CONTROL_STATUS that does not set the SYSTEM_MANAGER
 * bit is one GCS's own view and does not turn control on: the manager stays
 * permissive.
 */
static void test_non_manager_status_leaves_it_permissive(void)
{
    struct pm_emit out;
    pm_setup();

    /* A CONTROL_STATUS from another system naming itself, but not marked
     * SYSTEM_MANAGER. */
    mavlink_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.msgid = CONTROL_STATUS_MSGID;
    msg.len = CONTROL_STATUS_LEN;
    uint8_t *pl = (uint8_t *)&msg.payload64[0];
    pl[0] = 0x00;               /* SYSTEM_MANAGER not set */
    pl[1] = OTHER_SYSTEM_ID;
    payload_manager_handle_message(&pm, &msg, 1000000ULL, &out);
    CHECK(out.count == 0);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 702, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 702, &s));
    CHECK(s.result != PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
}

/* ---- A system-manager CONTROL_STATUS naming another system: the Client (a
 * different system) is refused NOT_IN_CONTROL for an arm, and the refusal
 * changes nothing.
 */
static void test_another_system_in_control_refuses_arm(void)
{
    struct pm_emit out;
    pm_setup();

    inject_control_status(OTHER_SYSTEM_ID, 0, &out);
    CHECK(out.count == 0);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 703, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 703, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
    CHECK(s.request_id == 703);
    CHECK(s.operation == PAYLOAD_OPERATION_ARM);
    /* The refusal executes nothing: the Function stays disarmed, so no state
     * report rides with the answer. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* ---- The controlling system proceeds: the same CONTROL_STATUS naming the
 * Client's own system lets its arm through.
 */
static void test_controlling_system_proceeds(void)
{
    struct pm_emit out;
    pm_setup();

    inject_control_status(TEST_REQ_SYSTEM_ID, 0, &out);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 704, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 704, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- The exempt stop: a generic DISARM (a non-protective Function) is a stop,
 * which "is never rejected for control," so the non-controlling system's stop
 * reaches the pipeline. Its own outcome is beside the point — only that the
 * control gate let it through.
 */
static void test_generic_stop_is_exempt_from_control(void)
{
    struct pm_emit out;
    pm_setup();

    inject_control_status(OTHER_SYSTEM_ID, 0, &out);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_DISARM, 1, 705, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 705, &s));
    CHECK(s.result != PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
}

/* ---- The manager's own system: "a request from a component of the Payload
 * Manager's own system ... is never rejected for control," even while another
 * system holds control.
 */
static void test_managers_own_system_never_refused(void)
{
    struct pm_emit out;
    pm_setup();

    inject_control_status(OTHER_SYSTEM_ID, 0, &out);

    request_from(MANAGER_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 706, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 706, &s));
    CHECK(s.result != PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
}

/* ---- gcs_main 0: no system in control, so a non-stop is refused while a stop
 * is still accepted.
 */
static void test_gcs_main_zero_refuses_non_stop_only(void)
{
    struct pm_emit out;
    pm_setup();

    inject_control_status(0, 0, &out);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 707, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 707, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_DISARM, 1, 708, 2001000ULL,
                 &out);
    CHECK(find_status(&out, 708, &s));
    CHECK(s.result != PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
}

/* ---- Multi-owner mode: a gcs_secondary member may send a state-changing
 * request that is not special (RESET), but only gcs_main may perform a special
 * controlled operation (ARM). The Client is the secondary here.
 */
static void test_secondary_sends_state_changing_but_not_special(void)
{
    struct pm_emit out;
    pm_setup();

    inject_control_status(OTHER_SYSTEM_ID, TEST_REQ_SYSTEM_ID, &out);

    /* RESET is state-changing and not special: a secondary may request it, so
     * the control gate does not refuse it. */
    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_RESET, 1, 709, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 709, &s));
    CHECK(s.result != PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);

    /* ARM is special: from a secondary that is not gcs_main, refused. */
    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 710, 2001000ULL,
                 &out);
    CHECK(find_status(&out, 710, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
}

/* ---- A protective stop is special: a non-controlling system's DISARM of a
 * protective Function is refused, while gcs_main's reaches the pipeline.
 */
static void test_protective_stop_needs_gcs_main(void)
{
    struct pm_emit out;
    pm_setup_protective();

    inject_control_status(OTHER_SYSTEM_ID, 0, &out);

    /* Function 2 is PROTECTIVE here, so its DISARM is a protective stop —
     * special, refused from a system that is not gcs_main. */
    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_DISARM, 2, 711, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 711, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
}

/* The same protective stop, now from gcs_main: accepted into the pipeline, not
 * refused for control. */
static void test_gcs_main_performs_protective_stop(void)
{
    struct pm_emit out;
    pm_setup_protective();

    inject_control_status(TEST_REQ_SYSTEM_ID, 0, &out);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_DISARM, 2, 712, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 712, &s));
    CHECK(s.result != PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
}

/* ---- The repeat of a step-5 refusal under the same key answers the recorded
 * refusal, as every sibling refusal suite proves (see test_stale_instance_
 * refused.c's replay case): the record claimed at step 4 holds the refusal,
 * and § Repeated Requests and Records says a repeat of a recorded request
 * "is never executed or checked again" — so it replays the refusal at the
 * time it was produced rather than re-deciding control or answering the
 * duplicate pair.
 */
static void test_repeat_of_control_refusal_answers_recorded(void)
{
    struct pm_emit out;
    pm_setup();

    inject_control_status(OTHER_SYSTEM_ID, 0, &out);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 715, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 715, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
    CHECK(s.result_time_usec == 2000000ULL);

    /* The identical request again under the same key, later on the clock. */
    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 715, 2500000ULL,
                 &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 715, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
    /* Not the duplicate pair: the recorded refusal is replayed as it was
     * answered, at the time it was produced. */
    CHECK(!(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN &&
            s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE));
    CHECK(s.result_time_usec == 2000000ULL);
    CHECK(s.result_time_usec != 2500000ULL);
    /* Answered from the record executes nothing either. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* ---- Mutation-proofing the secondary/special split: RESET is state-changing
 * but not special, so a gcs_secondary member may send it (above) while a
 * system in neither gcs_main nor gcs_secondary is refused NOT_IN_CONTROL for
 * the very same operation — the refusal here turns on list membership alone,
 * not on the special-controlled test.
 */
static void test_outsider_state_changing_refused(void)
{
    struct pm_emit out;
    pm_setup();

    /* gcs_main is OTHER_SYSTEM_ID, the one secondary is the Client's system;
     * system 4 is in neither list. */
    inject_control_status(OTHER_SYSTEM_ID, TEST_REQ_SYSTEM_ID, &out);

    request_from(OTHER_SYSTEM_ID + 1, PAYLOAD_OPERATION_RESET, 1, 716,
                 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 716, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
    /* The refusal executes nothing: a refused RESET leaves the Function
     * disarmed, so no state report rides with the answer. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* ---- Step 5 runs before step 6: an epoch probe (operation NONE) from a
 * non-controlling system is refused NOT_IN_CONTROL, while the same probe from
 * gcs_main reaches step 6 and answers UNSUPPORTED, naming the current epoch.
 */
static void test_probe_ordering_step_five_before_step_six(void)
{
    struct pm_emit out;
    pm_setup();

    inject_control_status(OTHER_SYSTEM_ID, 0, &out);

    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_NONE, 1, 713, 2000000ULL,
                 &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 713, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);

    /* From the controlling system, the probe reaches step 6 instead. */
    inject_control_status(TEST_REQ_SYSTEM_ID, 0, &out);
    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_NONE, 1, 714, 2001000ULL,
                 &out);
    CHECK(find_status(&out, 714, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
}

/* A PROFILE request from an arbitrary requester system at the bound
 * descriptor revision 1 and the bound profile version 1 (issue #36): the
 * ids decide the classification § Processing Order makes before step 4, so
 * step 5 reads them, not just the operation. */
static void profile_from(uint8_t sysid, uint16_t function_id,
                         uint16_t action_id, uint16_t property_id,
                         uint16_t binding_id, uint32_t request_id,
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
    req.descriptor_revision = 1;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = function_id;
    req.profile_version = 1;
    req.action_id = action_id;
    req.property_id = property_id;
    req.binding_id = binding_id;
    req.requester_system_id = sysid;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = PAYLOAD_OPERATION_PROFILE;
    mavlink_msg_payload_operation_request_encode(sysid, TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* The profile forms of the step-5 exemptions (issue #36): "Stops, cancels,
 * and profile property reads ... are never rejected for control." With no
 * GCS in control — the strictest reading, where only those are accepted
 * from other systems — a profile property read and a profile stop from
 * another system proceed, while a generic ARM beside them is refused. */
static void test_profile_read_and_stop_exempt_from_control(void)
{
    struct pm_emit out;
    pm_setup();
    inject_control_status(0, 0, &out);

    profile_from(TEST_REQ_SYSTEM_ID, 1, 0, 2, 2, 801, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 801, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    /* The dropper's action 1 is the profile stop (deactivate effect). */
    cfg_local = pm_config_dropper;
    payload_manager_init(&pm, &cfg_local);
    inject_control_status(0, 0, &out);
    profile_from(TEST_REQ_SYSTEM_ID, 1, 1, 0, 1, 802, 2001000ULL, &out);
    CHECK(find_status(&out, 802, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    /* Not vacuous: a non-exempt request from the same system is refused. */
    request_from(TEST_REQ_SYSTEM_ID, PAYLOAD_OPERATION_ARM, 1, 803,
                 2002000ULL, &out);
    CHECK(find_status(&out, 803, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
}

/* The action half of the special-controlled set (issue #36): "an action
 * that arms ... accepted from another system only when it is gcs_main". In
 * multi-owner mode the firearm's arm-effect action from a secondary answers
 * NOT_IN_CONTROL and runs nothing, while gcs_main performs it and a
 * property read from the secondary still proceeds. */
static void test_arm_effect_action_needs_gcs_main(void)
{
    struct pm_emit out;
    cfg_local = pm_config_firearm;
    payload_manager_init(&pm, &cfg_local);
    inject_control_status(OTHER_SYSTEM_ID, TEST_REQ_SYSTEM_ID, &out);

    profile_from(TEST_REQ_SYSTEM_ID, 1, 1, 0, 1, 811, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 811, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL);
    /* The refusal executes nothing: no state report rides with it. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    profile_from(TEST_REQ_SYSTEM_ID, 1, 0, 2, 2, 812, 2001000ULL, &out);
    CHECK(find_status(&out, 812, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    profile_from(OTHER_SYSTEM_ID, 1, 1, 0, 1, 813, 2002000ULL, &out);
    CHECK(find_status(&out, 813, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

int main(void)
{
    test_no_control_status_proceeds();
    test_non_manager_status_leaves_it_permissive();
    test_another_system_in_control_refuses_arm();
    test_controlling_system_proceeds();
    test_generic_stop_is_exempt_from_control();
    test_managers_own_system_never_refused();
    test_gcs_main_zero_refuses_non_stop_only();
    test_secondary_sends_state_changing_but_not_special();
    test_repeat_of_control_refusal_answers_recorded();
    test_outsider_state_changing_refused();
    test_protective_stop_needs_gcs_main();
    test_gcs_main_performs_protective_stop();
    test_probe_ordering_step_five_before_step_six();
    test_profile_read_and_stop_exempt_from_control();
    test_arm_effect_action_needs_gcs_main();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
