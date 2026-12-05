/* An operation request naming a target that is not there is rejected, not
 * ignored — and the cases the Processing Order silences are still silent.
 *
 * Seam: the payload manager core. Configuration and an injected clock in, an
 * inbound PAYLOAD_OPERATION_REQUEST in, emitted messages out. Every assertion
 * is on what the core emits — a status with its stage, result and echoed
 * ids, or the absence of any frame — never on internal fields.
 *
 * The authority is generic_payload.md § Processing Order. Step 6: "Any other
 * structurally invalid request is rejected: ... `INVALID_TARGET` for
 * `payload_id` or `function_id` 0." Step 7: "`INVALID_TARGET` when the
 * addressed payload or function does not exist." Both report stage REJECTED
 * ("Steps 5 to 13 ... report stage `REJECTED`"). Before them sit the steps
 * that answer by silence or by the record, and this suite pins the boundary
 * on both sides: step 1 ignores a request whose target pair names someone
 * else, and step 3 gives a request whose requester_system_id,
 * requester_component_id or session_id is 0 no status "because no status
 * could be matched to it" — the two silences read differently from the
 * rejection, and a Client that sent an unmatchable key or a foreign target
 * must not start getting statuses because the target happens to be absent.
 * The rejection also answers at the first check that fails, so it outranks
 * the step-8 stale epoch and never reaches the operation-`NONE` probe, which
 * step 6 refuses as `UNSUPPORTED` even when it addresses function 0.
 */
#include "pm_test_helpers.h"

static struct pm_config cfg_local;

/* The bomb row: payload id 11 with Functions 1 (command-detonate) and 2
 * (proximity). A payload_id of 99 or a function_id of 77 names something
 * this manager has never presented. */
static void pm_setup(void)
{
    cfg_local = pm_config_bomb;
    payload_manager_init(&pm, &cfg_local);
}

#define NO_SUCH_FUNCTION 77u
#define NO_SUCH_PAYLOAD  99u

/* One inbound PAYLOAD_OPERATION_REQUEST with every addressed field and every
 * key field under the test's control: the Payload and Function it names, the
 * target pair it is addressed at, the requester key, the operation and the
 * Instance epoch. The other fields carry the same plausible values the
 * shared helper agrees on. */
static void inject_target_request(uint16_t payload_id, uint16_t function_id,
                                  uint8_t target_system, uint8_t target_component,
                                  uint8_t requester_system_id,
                                  uint8_t requester_component_id,
                                  uint32_t session_id, uint8_t operation,
                                  uint32_t request_id, uint64_t instance_epoch,
                                  uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = instance_epoch;
    req.request_id = request_id;
    req.session_id = session_id;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = payload_id;
    req.function_id = function_id;
    req.requester_system_id = requester_system_id;
    req.requester_component_id = requester_component_id;
    req.target_system = target_system;
    req.target_component = target_component;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 requester_component_id,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* The suite's own Client asks for `operation` of `function_id` on this
 * Payload, under a fresh key, naming the current Instance. */
static void ask(uint16_t payload_id, uint16_t function_id, uint8_t operation,
                uint32_t request_id, uint64_t now_usec, struct pm_emit *out)
{
    inject_target_request(payload_id, function_id, pm.cfg->system_id,
                          pm.cfg->component_id, TEST_REQ_SYSTEM_ID,
                          TEST_REQ_COMPONENT_ID, 55, operation, request_id,
                          pm.instance_epoch, now_usec, out);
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

/* ---- The rejections (steps 6 and 7) ---- */

/* function_id 0 is structurally invalid (step 6): REJECTED with
 * INVALID_TARGET under the request's own key, echoing the 0 back so the
 * Client sees which half it got wrong, and executing nothing — no state
 * report, no pool, no window beside the refusal. */
static void test_function_id_zero_is_rejected_invalid_target(void)
{
    struct pm_emit out;
    pm_setup();

    ask(pm_config_bomb.payload_id, 0, PAYLOAD_OPERATION_ACTIVATE, 601,
        2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 601, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INVALID_TARGET);
    CHECK(s.function_id == 0);
    CHECK(s.payload_id == pm_config_bomb.payload_id);
    CHECK(s.operation == PAYLOAD_OPERATION_ACTIVATE);
    /* The refusal runs nothing. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);

    /* The refusal is a recorded outcome: the identical repeat is answered
     * from the record with the same refusal at the same time, not with the
     * UNKNOWN + DUPLICATE pair (§ Repeated Requests and Records). */
    ask(pm_config_bomb.payload_id, 0, PAYLOAD_OPERATION_ACTIVATE, 601,
        2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 601, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INVALID_TARGET);
    CHECK(s.result_time_usec == 2000000ULL);
}

/* A Function this Payload does not present (step 7): the same refusal,
 * naming the Function the request carried. Silence was the old answer; the
 * page promises a rejection. */
static void test_unknown_function_is_rejected_invalid_target(void)
{
    struct pm_emit out;
    pm_setup();

    ask(pm_config_bomb.payload_id, NO_SUCH_FUNCTION, PAYLOAD_OPERATION_ARM,
        611, 2000000ULL, &out);

    /* One frame: the status, and nothing else. */
    CHECK(out.count == 1);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 611, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INVALID_TARGET);
    CHECK(s.function_id == NO_SUCH_FUNCTION);
    CHECK(s.session_id == 55);
    CHECK(s.current_instance_epoch == pm.instance_epoch);
}

/* The Payload half, treated exactly as the Function half: payload_id 0 is
 * invalid (step 6) and a payload_id this manager has never presented names
 * a Payload that does not exist (step 7). Both are REJECTED with
 * INVALID_TARGET; neither is executed against the Payload that is here. */
static void test_unknown_payload_is_rejected_invalid_target(void)
{
    struct pm_emit out;
    pm_setup();

    /* A Payload id this manager does not present, naming a Function id it
     * does have: the address is wrong in the Payload half. */
    ask(NO_SUCH_PAYLOAD, 1, PAYLOAD_OPERATION_ARM, 621, 2000000ULL, &out);
    CHECK(out.count == 1);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 621, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INVALID_TARGET);
    CHECK(s.payload_id == NO_SUCH_PAYLOAD);

    /* payload_id 0. */
    ask(0, 1, PAYLOAD_OPERATION_ARM, 622, 2100000ULL, &out);
    CHECK(find_status(&out, 622, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INVALID_TARGET);
    CHECK(s.payload_id == 0);

    /* And the refusal is not the acceptance in disguise: the same request
     * naming this Payload answers COMPLETED under its own key. */
    ask(pm_config_bomb.payload_id, 1, PAYLOAD_OPERATION_ARM, 623,
        2200000ULL, &out);
    CHECK(find_status(&out, 623, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- The boundary, "not my message" side: step 1 stays silent ---- */

/* A request whose target pair names someone else is ignored without a
 * status (step 1) whatever it names — even a function_id 0 or a Function
 * that does not exist. The rejection of an absent target is this manager's
 * to answer; another manager's address is not an address at all here. */
static void test_target_naming_another_system_is_still_silent(void)
{
    struct pm_emit out;
    pm_setup();

    /* Someone else's system, and the target half broken besides. */
    inject_target_request(pm_config_bomb.payload_id, NO_SUCH_FUNCTION,
                          42, pm.cfg->component_id, TEST_REQ_SYSTEM_ID,
                          TEST_REQ_COMPONENT_ID, 55, PAYLOAD_OPERATION_ARM,
                          631, pm.instance_epoch, 2000000ULL, &out);
    CHECK(out.count == 0);

    inject_target_request(pm_config_bomb.payload_id, 0,
                          pm.cfg->system_id, 77, TEST_REQ_SYSTEM_ID,
                          TEST_REQ_COMPONENT_ID, 55, PAYLOAD_OPERATION_ARM,
                          632, pm.instance_epoch, 2100000ULL, &out);
    CHECK(out.count == 0);
}

/* ---- The boundary, "nothing could be matched" side: step 3 stays silent ---- */

/* A request whose requester key carries a 0 gets no status, because no
 * status could be matched to it (step 3). This silence outranks the steps
 * 6/7 rejection: the same unmatchable key naming this manager's own
 * Function, or no Function at all, is silent either way — a Client that
 * cannot name itself is not owed an INVALID_TARGET. */
static void test_zero_key_is_still_silent(void)
{
    struct pm_emit out;
    pm_setup();

    /* session_id 0 against a Function that exists: silent. */
    inject_target_request(pm_config_bomb.payload_id, 1,
                          pm.cfg->system_id, pm.cfg->component_id,
                          TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID,
                          0, PAYLOAD_OPERATION_ARM, 641, pm.instance_epoch,
                          2000000ULL, &out);
    CHECK(out.count == 0);

    /* requester_component_id 0 (the dialect invalidates it): silent. */
    inject_target_request(pm_config_bomb.payload_id, 1,
                          pm.cfg->system_id, pm.cfg->component_id,
                          TEST_REQ_SYSTEM_ID, 0,
                          55, PAYLOAD_OPERATION_ARM, 642, pm.instance_epoch,
                          2100000ULL, &out);
    CHECK(out.count == 0);

    /* session_id 0 naming a Function that does not exist: still silent —
     * step 3 answers before step 7 can reject. */
    inject_target_request(pm_config_bomb.payload_id, NO_SUCH_FUNCTION,
                          pm.cfg->system_id, pm.cfg->component_id,
                          TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID,
                          0, PAYLOAD_OPERATION_ARM, 643, pm.instance_epoch,
                          2200000ULL, &out);
    CHECK(out.count == 0);
}

/* ---- The rejection sits where the page puts it: step 6/7 before step 8 ---- */

/* "answers at the first check that fails": a request that names neither an
 * Instance it matches nor a Function that exists reads INVALID_TARGET, not
 * STALE_INSTANCE — the target half fails first. And the probe is untouched:
 * operation NONE is refused UNSUPPORTED by step 6 even when it addresses
 * function 0, because the page answers the operation half of step 6 first
 * and § Instance Changes needs the probe to bootstrap from any address. */
static void test_invalid_target_answers_before_the_stale_epoch(void)
{
    struct pm_emit out;
    pm_setup();

    const uint64_t stale_epoch = pm.instance_epoch + 7;
    inject_target_request(pm_config_bomb.payload_id, NO_SUCH_FUNCTION,
                          pm.cfg->system_id, pm.cfg->component_id,
                          TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID,
                          55, PAYLOAD_OPERATION_ARM, 651, stale_epoch,
                          2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 651, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INVALID_TARGET);
    CHECK(!(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE));
    /* The refusal still names the live Instance beside the epoch it echoed. */
    CHECK(s.current_instance_epoch == pm.instance_epoch);
    CHECK(s.requested_instance_epoch == stale_epoch);

    /* The probe, addressed at function 0: step 6's operation refusal, not
     * the target half. */
    inject_target_request(pm_config_bomb.payload_id, 0,
                          pm.cfg->system_id, pm.cfg->component_id,
                          TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID,
                          55, PAYLOAD_OPERATION_NONE, 652, stale_epoch,
                          2100000ULL, &out);
    CHECK(find_status(&out, 652, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(s.current_instance_epoch == pm.instance_epoch);
}

int main(void)
{
    test_function_id_zero_is_rejected_invalid_target();
    test_unknown_function_is_rejected_invalid_target();
    test_unknown_payload_is_rejected_invalid_target();
    test_target_naming_another_system_is_still_silent();
    test_zero_key_is_still_silent();
    test_invalid_target_answers_before_the_stale_epoch();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
