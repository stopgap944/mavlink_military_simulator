/* PROFILE requests resolve, refuse, and answer (issue #36).
 *
 * The deferral lifted: a PROFILE request used to be blanket-refused
 * UNSUPPORTED; now steps 10 to 12 of § Processing Order resolve it against
 * the capability profile bound to the addressed Function in the row table,
 * and none of the three rows' profile machinery is new protocol logic. Seam:
 * the payload manager core. Configuration and an injected clock in, inbound
 * PAYLOAD_OPERATION_REQUESTs with profile fields in, emitted messages out.
 * Every assertion is on what the core emits — stage, result, the echoed ids,
 * and the canonical-JSON output — never on internal fields.
 *
 * Normative clauses: generic_payload.md § Processing Order — step 6 "For
 * PROFILE, UNKNOWN_ACTION when action_id and property_id are both zero or
 * both nonzero or binding_id is 0, and INVALID_INPUT when input_len exceeds
 * 64"; step 10 "PROFILE_MISMATCH when descriptor_revision is 0 or does not
 * match the function's current descriptor, or, for PROFILE, when
 * profile_version does not match"; step 11 UNKNOWN_ACTION "when the action,
 * property, or binding does not resolve"; step 12 INVALID_INPUT "when the
 * input does not validate" — and § Stops, which gives a profile stop the
 * step-9 exception while its steps 8 and 10 stay checked; § Lifecycle
 * Preconditions, which gives an action that arms WRONG_STATE while ARMED
 * where the generic ARM completes with SUCCESS; and PAYLOAD_OPERATION_STATUS,
 * whose output "is defined only for a PROFILE request whose stage is
 * COMPLETED and whose result is SUCCESS" as the RFC 8785 serialisation of
 * the value read.
 */
#include "pm_test_helpers.h"

static struct pm_config cfg_local;

static void pm_setup(const struct pm_config *row)
{
    cfg_local = *row;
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

/* The description a well-formed PROFILE request on these rows names: this
 * Instance's descriptor revision 1 at the bound profile's version 1. */
#define PM_DESC_REV 1U
#define PM_PROFILE_VER 1U

/* One PROFILE request under the shared key and target, with the four
 * profile fields and the input under the test's control. `input_len` is
 * written even past the 64-byte field so a step-6 shape test can name 65;
 * the bytes themselves only need `input_len` minus the overflow to exist. */
static void inject_profile(uint32_t request_id, uint16_t function_id,
                           uint16_t profile_version, uint16_t action_id,
                           uint16_t property_id, uint16_t binding_id,
                           uint32_t descriptor_revision,
                           uint64_t request_time_usec, uint8_t time_basis,
                           const char *input, uint8_t input_len,
                           uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = request_time_usec;
    req.instance_epoch = pm.instance_epoch;
    req.request_id = request_id;
    req.session_id = 42;
    req.valid_for_msec = 1000;
    req.descriptor_revision = descriptor_revision;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = function_id;
    req.profile_version = profile_version;
    req.action_id = action_id;
    req.property_id = property_id;
    req.binding_id = binding_id;
    if (input != NULL && input_len <= 64) {
        memcpy(req.input, input, input_len);
    }
    req.input_len = input_len;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = time_basis;
    req.operation = PAYLOAD_OPERATION_PROFILE;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* Fresh (stamped now on the instance basis) forms at the current
 * descriptor: a property read, a property write, and an action. */
static void profile_read(uint32_t request_id, uint16_t function_id,
                         uint16_t property_id, uint16_t binding_id,
                         uint64_t now_usec, struct pm_emit *out)
{
    inject_profile(request_id, function_id, PM_PROFILE_VER, 0, property_id,
                   binding_id, PM_DESC_REV, now_usec,
                   PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, NULL, 0,
                   now_usec, out);
}

static void profile_write(uint32_t request_id, uint16_t function_id,
                          uint16_t property_id, uint16_t binding_id,
                          const char *value, uint64_t now_usec,
                          struct pm_emit *out)
{
    inject_profile(request_id, function_id, PM_PROFILE_VER, 0, property_id,
                   binding_id, PM_DESC_REV, now_usec,
                   PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, value,
                   (uint8_t)strlen(value), now_usec, out);
}

static void profile_action(uint32_t request_id, uint16_t function_id,
                           uint16_t action_id, uint16_t binding_id,
                           uint64_t now_usec, struct pm_emit *out)
{
    inject_profile(request_id, function_id, PM_PROFILE_VER, action_id, 0,
                   binding_id, PM_DESC_REV, now_usec,
                   PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, NULL, 0,
                   now_usec, out);
}

/* The stage/result pair a refused request must carry, plus the echoed ids:
 * every rejection "reports stage REJECTED" and answers under the request's
 * own key with its own profile fields. */
static void expect_refused(const struct pm_emit *out, uint32_t request_id,
                           uint16_t want_result)
{
    mavlink_payload_operation_status_t s;
    CHECK(find_status(out, request_id, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == want_result);
    CHECK(s.operation == PAYLOAD_OPERATION_PROFILE);
    /* No output is defined on a rejection. */
    CHECK(s.output_len == 0);
}

/* ---- property reads answer with the canonical output ---- */

/* The writable integer boots at the value the row declares and reads back
 * as its RFC 8785 serialisation: "3", one byte, under COMPLETED+SUCCESS —
 * the only stage/result pair whose output is defined. */
static void test_read_answers_canonical_int(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    profile_read(101, 1, 2, 2, 1000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 101, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.property_id == 2 && s.binding_id == 2);
    CHECK(s.output_len == 1 && s.output[0] == '3');
    /* A read observes: no state report, nothing else on the wire. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
}

/* A write accepts its canonical integer, completes with SUCCESS and no
 * output ("0 for ... a property write"), and the next read shows it. */
static void test_write_then_read(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    profile_write(111, 1, 2, 3, "7", 1000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 111, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.output_len == 0);

    memset(&out, 0, sizeof(out));
    profile_read(112, 1, 2, 2, 1001000ULL, &out);
    CHECK(find_status(&out, 112, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.output_len == 1 && s.output[0] == '7');
}

/* The malformed writes step 12 refuses with INVALID_INPUT on the row's
 * declared schema (integer, 1 to 8): a leading zero, a fraction, a plus
 * sign — each decodes to a value but is not its canonical serialisation —
 * and the two out-of-range values, which conform to nothing. A refusal
 * executes nothing: the following read still answers 3. */
static void test_malformed_writes_refused(void)
{
    static const char *const bad[] = { "07", "1.0", "+3", "0", "9", "-4" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        struct pm_emit out;
        pm_setup(&pm_config_bomb);

        inject_profile((uint32_t)(121 + i), 1, PM_PROFILE_VER, 0, 2, 3,
                       PM_DESC_REV, 1000000ULL,
                       PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, bad[i],
                       (uint8_t)strlen(bad[i]), 1000000ULL, &out);
        expect_refused(&out, (uint32_t)(121 + i),
                       PAYLOAD_OPERATION_RESULT_INVALID_INPUT);

        memset(&out, 0, sizeof(out));
        profile_read(199, 1, 2, 2, 1001000ULL, &out);
        mavlink_payload_operation_status_t s;
        CHECK(find_status(&out, 199, &s));
        CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
        CHECK(s.output_len == 1 && s.output[0] == '3');
    }
}

/* The read-only string property answers quoted — its canonical form — on
 * the firearm, whose row value fits the field. */
static void test_read_string_canonical(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_firearm);

    profile_read(131, 1, 3, 4, 1000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 131, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.output_len == 23);
    CHECK(memcmp(s.output, "\"firearm-semi-auto-A02\"", 23) == 0);
}

/* The bomb's factory string serialises past 64 bytes: the read completed
 * and the value validated, and the answer is COMPLETED with
 * OUTPUT_TOO_LARGE and no output, not a truncated one. */
static void test_output_too_large(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    profile_read(141, 1, 3, 4, 1000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 141, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_OUTPUT_TOO_LARGE);
    CHECK(s.output_len == 0);
}

/* ---- step 11: what does not resolve is UNKNOWN_ACTION ---- */

/* An action_id and a property_id no bound profile declares, an id of the
 * wrong kind (action 2 is the integer property), a binding the matched
 * property does not declare, a write on the read-only string, and a
 * Function with no profile bound at all: all UNKNOWN_ACTION, not the
 * blanket UNSUPPORTED this answer was before issue #36. */
static void test_unresolved_is_unknown_action(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    profile_action(151, 1, 9, 1, 1000000ULL, &out);
    expect_refused(&out, 151, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    memset(&out, 0, sizeof(out));
    profile_read(152, 1, 9, 2, 1001000ULL, &out);
    expect_refused(&out, 152, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    memset(&out, 0, sizeof(out));
    profile_action(153, 1, 2, 1, 1002000ULL, &out);
    expect_refused(&out, 153, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    memset(&out, 0, sizeof(out));
    profile_read(154, 1, 2, 7, 1003000ULL, &out);
    expect_refused(&out, 154, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    memset(&out, 0, sizeof(out));
    profile_write(155, 1, 3, 4, "\"x\"", 1004000ULL, &out);
    expect_refused(&out, 155, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    /* The proximity Function binds no profile: "no bound profile declares
     * that identifier" resolves it, step 10 passing and step 11 refusing. */
    memset(&out, 0, sizeof(out));
    profile_action(156, 2, 1, 1, 1005000ULL, &out);
    expect_refused(&out, 156, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);
}

/* Step 6 condemns the shapes before anything resolves: both or neither of
 * action_id and property_id, a zero binding_id — each UNKNOWN_ACTION — and
 * an input_len past the field, INVALID_INPUT. */
static void test_malformed_shapes_step_six(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    /* Both ids nonzero. */
    inject_profile(161, 1, PM_PROFILE_VER, 1, 2, 1, PM_DESC_REV,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   NULL, 0, 1000000ULL, &out);
    expect_refused(&out, 161, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    /* Neither id. */
    memset(&out, 0, sizeof(out));
    inject_profile(162, 1, PM_PROFILE_VER, 0, 0, 1, PM_DESC_REV,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   NULL, 0, 1001000ULL, &out);
    expect_refused(&out, 162, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    /* Zero binding_id. */
    memset(&out, 0, sizeof(out));
    inject_profile(163, 1, PM_PROFILE_VER, 1, 0, 0, PM_DESC_REV,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   NULL, 0, 1002000ULL, &out);
    expect_refused(&out, 163, PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION);

    /* input_len past 64 — a shape refusal whatever the input says. */
    memset(&out, 0, sizeof(out));
    inject_profile(164, 1, PM_PROFILE_VER, 0, 2, 3, PM_DESC_REV,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   "3", 65, 1003000ULL, &out);
    expect_refused(&out, 164, PAYLOAD_OPERATION_RESULT_INVALID_INPUT);
}

/* ---- step 10: the request names its description or is refused ---- */

/* The wrong descriptor revision and revision 0 are PROFILE_MISMATCH; the
 * right revision with the wrong profile_version — of the profile that
 * declares the id — likewise. The matching pair passes. */
static void test_descriptor_revision_checked(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    /* The revision the generic suites send (3) is wrong for a PROFILE. */
    inject_profile(171, 1, PM_PROFILE_VER, 0, 2, 2, 3,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   NULL, 0, 1000000ULL, &out);
    expect_refused(&out, 171, PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH);

    memset(&out, 0, sizeof(out));
    inject_profile(172, 1, PM_PROFILE_VER, 0, 2, 2, 0,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   NULL, 0, 1001000ULL, &out);
    expect_refused(&out, 172, PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH);

    memset(&out, 0, sizeof(out));
    inject_profile(173, 1, 2, 0, 2, 2, PM_DESC_REV,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   NULL, 0, 1002000ULL, &out);
    expect_refused(&out, 173, PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH);

    /* The matching revision passes the gate: same request as 171 with
     * descriptor 1 reads the value. */
    memset(&out, 0, sizeof(out));
    inject_profile(174, 1, PM_PROFILE_VER, 0, 2, 2, PM_DESC_REV,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   NULL, 0, 1003000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 174, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.output_len == 1 && s.output[0] == '3');
}

/* The refusal has no side effect even when it would have run: a write
 * refused on its version leaves the property at its old value. */
static void test_mismatch_write_runs_nothing(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    inject_profile(181, 1, 2, 0, 2, 3, PM_DESC_REV,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   "5", 1, 1000000ULL, &out);
    expect_refused(&out, 181, PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH);

    memset(&out, 0, sizeof(out));
    profile_read(182, 1, 2, 2, 1001000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 182, &s));
    CHECK(s.output_len == 1 && s.output[0] == '3');
}

/* ---- actions: the lifecycleEffect moves the ladder ---- */

/* The bomb's action 1 carries lifecycleEffect activate: armed by the
 * generic ARM (whose descriptor_revision stays unchecked for a generic
 * operation), the action starts the run — reported exactly as the generic
 * ACTIVATE would be — and the Function COMPLETED is what the state report
 * shows when the detonation ends. */
static void test_action_activates_bomb(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 51, 42,
                             1000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 51, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    memset(&out, 0, sizeof(out));
    profile_action(191, 1, 1, 1, 1001000ULL, &out);
    CHECK(find_status(&out, 191, &s));
    CHECK(s.operation == PAYLOAD_OPERATION_PROFILE);
    CHECK(s.action_id == 1 && s.binding_id == 1);
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);

    /* The run ends on the next tick, like the generic activation's. */
    memset(&out, 0, sizeof(out));
    payload_manager_tick(&pm, 1002000ULL, &out);
    CHECK(find_status(&out, 191, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
}

/* The firearm's action 1 carries lifecycleEffect arm: from DISARMED it
 * arms, COMPLETED+SUCCESS with the ARMED state report beside it. */
static void test_action_arms_firearm(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_firearm);

    profile_action(201, 1, 1, 1, 1000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 201, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* The action/generic split the Lifecycle Preconditions table draws: the
 * generic ARM of an ARMED Function completes with SUCCESS and changes
 * nothing, the action that arms gets WRONG_STATE — "since its input would
 * not be applied". */
static void test_arm_action_while_armed_wrong_state(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_firearm);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 52, 42,
                             1000000ULL, &out);
    memset(&out, 0, sizeof(out));
    profile_action(211, 1, 1, 1, 1001000ULL, &out);
    expect_refused(&out, 211, PAYLOAD_OPERATION_RESULT_WRONG_STATE);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    /* The generic repeat of the state already reached still completes. */
    memset(&out, 0, sizeof(out));
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 53, 42,
                             1002000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 53, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* The dropper's action 1 carries lifecycleEffect deactivate — a profile
 * stop. It gets the step-9 exception: stamped 0 on the UNKNOWN basis, the
 * pair only a stop may carry, it still runs, completing with SUCCESS from
 * a resting Function and moving nothing. */
static void test_profile_stop_exception(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_dropper);

    inject_profile(221, 1, PM_PROFILE_VER, 1, 0, 1, PM_DESC_REV,
                   0, PAYLOAD_TIME_BASIS_UNKNOWN, NULL, 0,
                   1000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 221, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* A profile stop is still a PROFILE request: its step 10 stays checked,
 * so the same stop under the wrong descriptor revision is
 * PROFILE_MISMATCH — and, not being a stop under a description the
 * requester never named, its step 9 too: the zero-stamp UNKNOWN-basis
 * pair only a stop may carry gets EXPIRED. */
static void test_profile_stop_checks_ten_and_nine(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_dropper);

    inject_profile(231, 1, PM_PROFILE_VER, 1, 0, 1, 3,
                   0, PAYLOAD_TIME_BASIS_UNKNOWN, NULL, 0,
                   1000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 231, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    /* Step 9 sits before step 10 and the stop exception does not reach a
     * request that is not a stop: EXPIRED answers first. */
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED);

    /* A wrong revision with fresh fields answers PROFILE_MISMATCH. */
    memset(&out, 0, sizeof(out));
    profile_action(232, 1, 1, 1, 1001000ULL, &out);
    inject_profile(233, 1, PM_PROFILE_VER, 1, 0, 1, 9,
                   1002000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   NULL, 0, 1002000ULL, &out);
    CHECK(find_status(&out, 233, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH);
}

/* ---- input, epochs, and the recorded output ---- */

/* An action on these rows declares no inputSchema, so a carried input "does
 * not validate" at step 12. */
static void test_action_input_without_schema(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    inject_profile(241, 1, PM_PROFILE_VER, 1, 0, 1, PM_DESC_REV,
                   1000000ULL, PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                   "3", 1, 1000000ULL, &out);
    expect_refused(&out, 241, PAYLOAD_OPERATION_RESULT_INVALID_INPUT);
}

/* A PROFILE request's step 8 stays checked — a stale epoch is
 * STALE_INSTANCE before anything resolves. */
static void test_stale_epoch_refused(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = 1000000ULL;
    req.instance_epoch = pm.instance_epoch + 1;
    req.request_id = 251;
    req.session_id = 42;
    req.valid_for_msec = 1000;
    req.descriptor_revision = PM_DESC_REV;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = 1;
    req.profile_version = PM_PROFILE_VER;
    req.property_id = 2;
    req.binding_id = 2;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = PAYLOAD_OPERATION_PROFILE;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, 1000000ULL, &out);
    expect_refused(&out, 251, PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
}

/* The record keeps the output: a repeat of the read under its own key
 * replays "the recorded stage, result, and output" — still "3" after the
 * property has been written past it. */
static void test_repeat_replays_recorded_output(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    profile_read(261, 1, 2, 2, 1000000ULL, &out);
    memset(&out, 0, sizeof(out));
    profile_write(262, 1, 2, 3, "5", 1001000ULL, &out);

    memset(&out, 0, sizeof(out));
    profile_read(261, 1, 2, 2, 1002000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 261, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.output_len == 1 && s.output[0] == '3');
    /* The replay is the whole answer: one status, no re-execution. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
}

/* The writable property is Instance state: a written value belongs to the
 * Instance, and the next Instance boots the row's initial again. */
static void test_written_value_is_instance_state(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    profile_write(271, 1, 2, 3, "6", 1000000ULL, &out);
    memset(&out, 0, sizeof(out));
    profile_read(272, 1, 2, 2, 1001000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 272, &s));
    CHECK(s.output_len == 1 && s.output[0] == '6');

    payload_manager_restart_instance(&pm, 1002000ULL, &out);
    memset(&out, 0, sizeof(out));
    profile_read(273, 1, 2, 2, 1004000ULL, &out);
    CHECK(find_status(&out, 273, &s));
    CHECK(s.output_len == 1 && s.output[0] == '3');
}

/* ---- what the gates have to say about a PROFILE request (review #54) ---- */

/* A cancel naming the PROFILE run, under the shared session 42 this suite's
 * requests use. § Cancellation step 6: UNSUPPORTED when the target is a
 * property request or an operation not declared cancellable — no shipped row
 * declares a cancel bound for a profile action, so the cancel is refused
 * with the target's current stage and changes nothing. */
static void inject_cancel(uint32_t target_request_id, uint16_t function_id,
                          uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_cancel_t c;
    memset(&c, 0, sizeof(c));
    c.request_time_usec = now_usec;
    c.request_id = target_request_id;
    c.session_id = 42;
    c.valid_for_msec = 1000;
    c.payload_id = pm.cfg->payload_id;
    c.function_id = function_id;
    c.target_system = pm.cfg->system_id;
    c.target_component = pm.cfg->component_id;
    c.requester_system_id = TEST_REQ_SYSTEM_ID;
    c.requester_component_id = TEST_REQ_COMPONENT_ID;
    c.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    mavlink_msg_payload_operation_cancel_encode(TEST_REQ_SYSTEM_ID,
                                                TEST_REQ_COMPONENT_ID,
                                                &msg, &c);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* A cancel of a profile action in flight: refused UNSUPPORTED at the run's
 * current stage, and the run carries on to its own COMPLETED — refusing a
 * cancellation cannot turn a running request into a rejected one. */
static void test_cancel_of_profile_run_unsupported(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 54, 42,
                             1000000ULL, &out);
    memset(&out, 0, sizeof(out));
    profile_action(301, 1, 1, 1, 1001000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 301, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    memset(&out, 0, sizeof(out));
    inject_cancel(301, 1, 1001500ULL, &out);
    CHECK(find_status(&out, 301, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(s.cancel_time_usec == 1001500ULL);

    /* The refused cancel changed nothing: the run completes as if it were
     * never cancelled. */
    memset(&out, 0, sizeof(out));
    payload_manager_tick(&pm, 1002000ULL, &out);
    CHECK(find_status(&out, 301, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* "while any operation is outstanding, the function is busy for every
 * request other than a stop or a property read": a write that arrives
 * mid-Activation is refused UNAVAILABLE and lands nowhere — the read after
 * the run still answers the old value. */
static void test_write_while_run_outstanding(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_bomb);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 55, 42,
                             1000000ULL, &out);
    memset(&out, 0, sizeof(out));
    profile_action(311, 1, 1, 1, 1001000ULL, &out);
    memset(&out, 0, sizeof(out));
    profile_write(312, 1, 2, 3, "7", 1001500ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 312, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNAVAILABLE);

    memset(&out, 0, sizeof(out));
    payload_manager_tick(&pm, 1002000ULL, &out);
    memset(&out, 0, sizeof(out));
    profile_read(313, 1, 2, 2, 1003000ULL, &out);
    CHECK(find_status(&out, 313, &s));
    CHECK(s.output_len == 1 && s.output[0] == '3');
}

/* The read and write stand above the fault gate by the manager's
 * prevents-list stance (§10, ADR-0005): with a Fail-safe raised — proven by
 * the generic ARM refusing INHIBITED beside it — the property read still
 * answers its value and the write still lands. */
static void test_property_read_write_escape_fault_gate(void)
{
    struct pm_emit out;
    cfg_local = pm_config_bomb;
    cfg_local.fault_profile = PM_FAULT_PROFILE_FAIL_SAFE;
    cfg_local.fault_seed = 1;
    cfg_local.fault_gap_min_usec = 1000;
    cfg_local.fault_gap_max_usec = 1000;
    payload_manager_init(&pm, &cfg_local);

    /* The seeded timer arms on the first tick and lands the fault one gap
     * later; the Fail-safe then holds until restart. */
    payload_manager_tick(&pm, 1000000ULL, &out);
    memset(&out, 0, sizeof(out));
    payload_manager_tick(&pm, 1002000ULL, &out);

    /* The fault is really up: a generic ARM refuses INHIBITED. */
    memset(&out, 0, sizeof(out));
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 56, 42,
                             1003000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 56, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INHIBITED);

    memset(&out, 0, sizeof(out));
    profile_read(321, 1, 2, 2, 1004000ULL, &out);
    CHECK(find_status(&out, 321, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.output_len == 1 && s.output[0] == '3');

    memset(&out, 0, sizeof(out));
    profile_write(322, 1, 2, 3, "5", 1005000ULL, &out);
    CHECK(find_status(&out, 322, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    memset(&out, 0, sizeof(out));
    profile_read(323, 1, 2, 2, 1006000ULL, &out);
    CHECK(find_status(&out, 323, &s));
    CHECK(s.output_len == 1 && s.output[0] == '5');
}

int main(void)
{
    test_read_answers_canonical_int();
    test_write_then_read();
    test_malformed_writes_refused();
    test_read_string_canonical();
    test_output_too_large();
    test_unresolved_is_unknown_action();
    test_malformed_shapes_step_six();
    test_descriptor_revision_checked();
    test_mismatch_write_runs_nothing();
    test_action_activates_bomb();
    test_action_arms_firearm();
    test_arm_action_while_armed_wrong_state();
    test_profile_stop_exception();
    test_profile_stop_checks_ten_and_nine();
    test_action_input_without_schema();
    test_stale_epoch_refused();
    test_repeat_replays_recorded_output();
    test_written_value_is_instance_state();
    test_cancel_of_profile_run_unsupported();
    test_write_while_run_outstanding();
    test_property_read_write_escape_fault_gate();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
