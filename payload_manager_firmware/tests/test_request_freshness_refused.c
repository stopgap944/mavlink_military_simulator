/* An unfresh request is refused (issue #31: the step-9 gate was missing).
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound PAYLOAD_OPERATION_REQUESTs in, emitted messages out. Every
 * assertion is on what the core emits — stage, result, the status key, and
 * which reports ride with the answer — never on internal fields.
 *
 * Normative clauses: generic_payload.md § Processing Order step 9 —
 * "`EXPIRED` when `request_time_usec` is 0, `time_basis` is `UNKNOWN`,
 * `valid_for_msec` is 0 or greater than 60000, or the request has expired,
 * is stamped later than the _Payload Manager_'s current time by more than
 * its tolerance for clock error, or its age cannot be evaluated" — and
 * "Steps 5 to 13 ... report stage `REJECTED`". § Stops is the stop's step-9
 * exception: "Rejected only when its lifetime has demonstrably ended", the
 * `UNKNOWN`-basis-and-0-stamp pair it "may carry", and its lifetime "clamped
 * to 60000 ms" while still "nonzero".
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

/* One inbound request with the three freshness fields under the test's
 * control — the stamp, its basis and the declared lifetime — on the shared
 * key and target the other suites agree on, aimed at the current Instance.
 * The clock the manager runs on is `now_usec`. */
static void inject_freshness_request(uint8_t operation, uint32_t request_id,
                                     uint64_t request_time_usec,
                                     uint8_t time_basis,
                                     uint32_t valid_for_msec,
                                     uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = request_time_usec;
    req.instance_epoch = pm.instance_epoch;
    req.request_id = request_id;
    req.session_id = 77;
    req.valid_for_msec = valid_for_msec;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = 1;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = time_basis;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static void ask_fresh_arm(uint32_t request_id, uint64_t now_usec,
                          struct pm_emit *out)
{
    inject_freshness_request(PAYLOAD_OPERATION_ARM, request_id, now_usec,
                             PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 1000,
                             now_usec, out);
}

/* ---- The five unfresh answers, each on an ARM of the disarmed bomb
 * Function: REJECTED + EXPIRED, the request's own key, and nothing executed
 * — a status alone, with the Function still DISARMED on the wire.
 */
static void expect_expired_refusal(uint8_t operation, uint32_t request_id,
                                   uint64_t request_time_usec,
                                   uint8_t time_basis,
                                   uint32_t valid_for_msec, uint64_t now_usec)
{
    struct pm_emit out;
    pm_setup();

    inject_freshness_request(operation, request_id, request_time_usec,
                             time_basis, valid_for_msec, now_usec, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, request_id, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED);
    CHECK(s.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.requester_component_id == TEST_REQ_COMPONENT_ID);
    /* Nothing executed: no co-issued report, and the Function stays where it
     * was — disarmed, whatever the refused request asked for. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0,
                          now_usec + 1000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

static void test_zero_stamp_refused_expired(void)
{
    expect_expired_refusal(PAYLOAD_OPERATION_ARM, 701, 0,
                           PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 1000,
                           2000000ULL);
}

static void test_unknown_basis_refused_expired(void)
{
    expect_expired_refusal(PAYLOAD_OPERATION_ARM, 702, 2000000ULL,
                           PAYLOAD_TIME_BASIS_UNKNOWN, 1000, 2000000ULL);
}

static void test_zero_lifetime_refused_expired(void)
{
    expect_expired_refusal(PAYLOAD_OPERATION_ARM, 703, 2000000ULL,
                           PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 0,
                           2000000ULL);
}

static void test_over_long_lifetime_refused_expired(void)
{
    /* The field is uint32_t, so the whole > 60000 range is reachable; the
     * request half of the rule refuses it, no clamp. */
    expect_expired_refusal(PAYLOAD_OPERATION_ARM, 704, 2000000ULL,
                           PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 60001,
                           2000000ULL);
}

static void test_age_past_lifetime_refused_expired(void)
{
    /* Stamped 10 s ago with a 1 s lifetime: age past the lifetime. The
     * refusal sits at step 9, before the capability check could have taken
     * the ARM. */
    expect_expired_refusal(PAYLOAD_OPERATION_ARM, 705, 2000000ULL,
                           PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 1000,
                           12000000ULL);
}

/* ---- The guard against over-refusal: the fresh request — stamped at
 * receipt on the instance basis inside its lifetime — is still served, the
 * arm taking effect with its state report.
 */
static void test_fresh_request_still_accepted(void)
{
    struct pm_emit out;
    pm_setup();

    ask_fresh_arm(711, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 711, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- The gate order the dialect fixes: step 8 answers before step 9, and
 * step 6 before both. A stale epoch beside unfresh fields reads
 * STALE_INSTANCE, and the probe with the same unfresh fields keeps its
 * step-6 UNSUPPORTED — the freshness gate sits where Processing Order puts
 * it, between the epoch check and the capability check, and swallows
 * neither.
 */
static void test_stale_epoch_answers_before_the_freshness_gate(void)
{
    struct pm_emit out;
    pm_setup();

    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.instance_epoch = 12; /* not current */
    req.request_id = 721;
    req.session_id = 77;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = 1;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.operation = PAYLOAD_OPERATION_ARM;

    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 721, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
    CHECK(!(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED));

    /* The probe with every freshness field at 0: step 6 answers the
     * operation half first. */
    memset(&req, 0, sizeof(req));
    req.instance_epoch = pm.instance_epoch;
    req.request_id = 722;
    req.session_id = 77;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = 1;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, 2001000ULL, &out);
    CHECK(find_status(&out, 722, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(!(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED));
}

/* ---- § Stops, the step-9 exception: a stop "is rejected only when its
 * lifetime has demonstrably ended", and "a requester with neither a current
 * TIMESYNC estimate ... nor trusted UTC sends `time_basis` `UNKNOWN` with
 * `request_time_usec` 0, which only a stop may carry". The epoch-lost
 * Client's recovery DISARM, stamped 0 on an UNKNOWN basis, must make the
 * Function safe — refused EXPIRED here, it would leave an armed Function
 * armed. The refused request is not the answer: the DISARM completes and
 * the state moves to DISARMED.
 */
static void test_stop_with_zero_stamp_unknown_basis_still_acts(void)
{
    struct pm_emit out;
    pm_setup();

    ask_fresh_arm(731, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 731, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);

    inject_freshness_request(PAYLOAD_OPERATION_DISARM, 732, 0,
                             PAYLOAD_TIME_BASIS_UNKNOWN, 1000, 2001000ULL,
                             &out);
    CHECK(find_status(&out, 732, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

/* ---- The rest of the stop exception, exactly as § Stops draws it: a
 * lifetime over 60000 ms "is treated as having a lifetime of 60000 ms", the
 * lifetime "must still be nonzero", and a stop is refused once its lifetime
 * has demonstrably ended.
 */
static void test_stop_lifetime_clamped_but_still_must_end(void)
{
    struct pm_emit out;
    pm_setup();

    ask_fresh_arm(741, 2000000ULL, &out);

    /* 70000 ms over the cap: clamped to 60000, not refused. */
    inject_freshness_request(PAYLOAD_OPERATION_DISARM, 742, 2001000ULL,
                             PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 70000,
                             2001000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 742, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(!(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED));
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);

    /* A stop whose lifetime is 0 is refused: the clamp covers the over-long
     * lifetime, never the absent one. It changes nothing: the Function
     * rearms, then the refused stop leaves it ARMED. */
    ask_fresh_arm(743, 2002000ULL, &out);
    inject_freshness_request(PAYLOAD_OPERATION_DISARM, 744, 2003000ULL,
                             PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 0,
                             2003000ULL, &out);
    CHECK(find_status(&out, 744, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    /* Demonstrably ended: stamped 61 s before receipt with a 70000 ms
     * lifetime clamped to 60000 — the one expiry a stop is refused for.
     * Still ARMED under the refusal. */
    inject_freshness_request(PAYLOAD_OPERATION_DISARM, 745, 2000000ULL,
                             PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 70000,
                             63000000ULL, &out);
    CHECK(find_status(&out, 745, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 63001000ULL,
                          &out);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- The refusal is recorded like every other step 5-13 answer (§
 * Repeated Requests and Records): the repeat under the same key answers the
 * recorded refusal at the time it was produced, and a fix that re-ran the
 * freshness gate per repeat would eventually serve a request the dialect
 * says was refused.
 */
static void test_repeat_of_expired_request_answers_recorded_refusal(void)
{
    struct pm_emit out;
    pm_setup();

    inject_freshness_request(PAYLOAD_OPERATION_ARM, 751, 0,
                             PAYLOAD_TIME_BASIS_UNKNOWN, 1000, 2000000ULL,
                             &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 751, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED);
    CHECK(s.result_time_usec == 2000000ULL);

    /* The same key again, fresh fields and a later clock: the record
     * answers, nothing re-checked. */
    memset(&out, 0, sizeof(out));
    ask_fresh_arm(751, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 751, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED);
    CHECK(s.result_time_usec == 2000000ULL);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

int main(void)
{
    test_zero_stamp_refused_expired();
    test_unknown_basis_refused_expired();
    test_zero_lifetime_refused_expired();
    test_over_long_lifetime_refused_expired();
    test_age_past_lifetime_refused_expired();
    test_fresh_request_still_accepted();
    test_stale_epoch_answers_before_the_freshness_gate();
    test_stop_with_zero_stamp_unknown_basis_still_acts();
    test_stop_lifetime_clamped_but_still_must_end();
    test_repeat_of_expired_request_answers_recorded_refusal();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
