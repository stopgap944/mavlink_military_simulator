/* Activation duration and the stage sequence it lets the wire show.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound operation requests and ticks in, emitted messages out. Every
 * assertion is on what the core emits — message id, stage, result, selector
 * fields, report sequence, epoch fields — never on internal fields or wire
 * byte counts.
 *
 * The clause: deps/mavlink-military/docs/en/services/generic_payload.md
 * § Operations, the activation-pattern table (the "Final status" column for
 * SINGLE/MULTIPLE: "COMPLETED with SUCCESS when the action finishes"), and
 * § Processing Order's discipline that a REJECTED is "never reported under a
 * status key for which ACCEPTED or EXECUTING has been reported".
 *
 * The generated dialect headers spell out the stage-and-result pairs a
 * receiver will not discard (military.xml PAYLOAD_OPERATION_STAGE: "A
 * receiver discards a status with any other pair and treats the outcome as
 * unknown"): RECEIVED/ACCEPTED/EXECUTING/CANCELLING carry UNKNOWN; COMPLETED
 * carries SUCCESS, OUTPUT_TOO_LARGE or FAILED; FAILED carries UNKNOWN, FAULT,
 * FAILED, UNAVAILABLE, INHIBITED or STALE_INSTANCE; REJECTED carries a
 * rejection reason; CANCELLED carries CANCELLED or PREEMPTED; UNKNOWN carries
 * UNKNOWN or DUPLICATE. Only those pairs appear on the wire from this module.
 *
 * The duration itself is a row of the Function's configuration and is scaled
 * by the same bench knob that compresses the Safe separation timer, so the
 * tests pick their own number and prove the manager reads it. A duration of
 * zero preserves the next-tick behaviour the existing rows already rely on.
 */
#include "pm_test_helpers.h"

/* A copy of the bomb row: the duration is per-Function configuration, so a
 * test that wants a run to occupy real time sets it here and starts the
 * manager against the modified table. The Safe separation window is closed
 * by default in these tests so the arm-delay gate does not shape the
 * assertions; the scaling knob is proved separately. */
static struct pm_config cfg_local;

static void pm_setup_with_duration(uint32_t duration_usec)
{
    cfg_local = pm_config_bomb;
    cfg_local.functions[0].activation_duration_usec = duration_usec;
    cfg_local.safe_separation_duration_usec = 0;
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

/* True when a COMPLETED status has been emitted under this key in this
 * batch. The mutation-check assertions use this rather than a strict
 * "no OPERATION_STATUS at all", because inside the interval the manager
 * legitimately reports EXECUTING once per run, and the check wants to say
 * "the completion has not arrived yet", not "nothing was reported". */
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

static bool find_payload_resource(const struct pm_emit *out, uint16_t function_id,
                                  mavlink_payload_resource_t *r)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_RESOURCE) {
            continue;
        }
        mavlink_msg_payload_resource_decode(&out->msgs[i], r);
        if (r->function_id == function_id) {
            return true;
        }
    }
    return false;
}

static bool find_inhibit(const struct pm_emit *out, uint16_t function_id,
                         uint16_t inhibit_id, mavlink_payload_inhibit_t *rec)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&out->msgs[i], &r);
        if (r.function_id == function_id && r.inhibit_id == inhibit_id) {
            *rec = r;
            return true;
        }
    }
    return false;
}

static bool find_measurement(const struct pm_emit *out, uint16_t function_id,
                             mavlink_payload_measurement_t *m)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) {
            continue;
        }
        mavlink_payload_measurement_t d;
        mavlink_msg_payload_measurement_decode(&out->msgs[i], &d);
        if (d.function_id == function_id) {
            *m = d;
            return true;
        }
    }
    return false;
}

/* ---- Acceptance: a granted Activation reports ACCEPTED at the grant,
 * EXECUTING while it runs, and COMPLETED with SUCCESS at the end of the
 * configured interval. The three are three moments on the wire, not one.
 *
 * The duration is the test's own number, and the tick times below are
 * hard-coded to it rather than derived from it: change the configured
 * duration without changing the tick times and the suite goes red. That is
 * the mutation check the LEAD-NOTES ask for on a time-shaped assertion,
 * and it is what proves the manager reads the row rather than a wait it
 * invented for itself.
 */
static void test_granted_activation_reports_accepted_executing_completed(void)
{
    struct pm_emit out;
    pm_setup_with_duration(2000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 301, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 2100000ULL, &out);

    /* Grant: ACCEPTED under the request's own key, and the Function is on
     * ACTIVATING on the wire. ACCEPTED is permitted latitude (spec:
     * "ACCEPTED is never mandated, only shown"), not a mandate; we emit it
     * because the sequence diagrams show it.
     *
     * Dialect: PAYLOAD_OPERATION_STAGE — "RECEIVED, ACCEPTED, EXECUTING, and
     * CANCELLING carry UNKNOWN". */
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);

    /* First tick inside the interval (0.5 s into a 2 s run): the run is in
     * progress, so EXECUTING is reported under the same key. */
    payload_manager_tick(&pm, 2600000ULL, &out);
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);

    /* The tick that lands on the end instant of the configured 2 s interval
     * still finds the run inside the interval: the run closes on the first
     * tick strictly later than the end (same discipline the Safe separation
     * window uses). No further status is emitted: EXECUTING has been said
     * once for this run and nothing has changed. */
    payload_manager_tick(&pm, 4100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    /* One microsecond past the end of the configured interval: the run
     * closes with COMPLETED and SUCCESS, and the Function reaches the
     * pattern's post-Activation state (SINGLE on a spent pool: COMPLETED).
     * Dialect: PAYLOAD_OPERATION_STAGE — "COMPLETED carries SUCCESS". */
    payload_manager_tick(&pm, 4100001ULL, &out);
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
}

/* ---- Mutation check: the configured number drives the interval. A shorter
 * duration completes sooner; a longer one later. Same assertions, different
 * numbers. This is what proves the test sees the number rather than some
 * hard-coded wait inside the manager.
 */
static void test_the_completion_reads_the_duration_on_its_own_row(void)
{
    struct pm_emit out;
    struct pm_config other;

    /* A longer row: the same completion happens later. */
    other = pm_config_bomb;
    other.functions[0].activation_duration_usec = 4000000u;
    other.safe_separation_duration_usec = 0;
    payload_manager_init(&pm, &other);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 700, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 701, 55, 2100000ULL, &out);
    /* 2.5 s after the grant the longer row is still inside its interval: the
     * completion has not arrived. The first tick after the grant does report
     * EXECUTING, so the check is on COMPLETED rather than on the total
     * status count. */
    payload_manager_tick(&pm, 2100000ULL + 2500000ULL, &out);
    CHECK(!completed_for(&out, 701));
    /* 4 s and one microsecond after the grant it completes. */
    payload_manager_tick(&pm, 2100000ULL + 4000000ULL + 1ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 701, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    /* A shorter row: the same completion happens sooner. The tick times are
     * the test's own, so changing the row's duration moves the completion
     * and this test's later assertion fails — the mutation the LEAD-NOTES
     * ask for on a time-shaped assertion. */
    other = pm_config_bomb;
    other.functions[0].activation_duration_usec = 1000000u;
    other.safe_separation_duration_usec = 0;
    payload_manager_init(&pm, &other);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 710, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 711, 55, 2100000ULL, &out);
    /* 500 ms after the grant the shorter row is still running: EXECUTING
     * may be reported, COMPLETED may not. */
    payload_manager_tick(&pm, 2100000ULL + 500000ULL, &out);
    CHECK(!completed_for(&out, 711));
    /* 1 s and one microsecond after the grant it completes. */
    payload_manager_tick(&pm, 2100000ULL + 1000000ULL + 1ULL, &out);
    CHECK(find_status(&out, 711, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- Acceptance: the bench knob that compresses the Safe separation timer
 * also compresses the Activation interval, so a capture can run at full
 * speed (scale 1.0) or compressed (scale < 1.0) from the same row.
 */
static void test_activation_duration_is_scaled_by_the_bench_knob(void)
{
    struct pm_emit out;
    struct pm_config cfg;

    cfg = pm_config_bomb;
    cfg.functions[0].activation_duration_usec = 20000000u; /* device truth */
    cfg.bench_time_scale = 1.0f / 10.0f;                    /* one tenth */
    payload_manager_init(&pm, &cfg);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 800, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 801, 55, 2100000ULL, &out);

    /* The scaled interval is 2 s: the tick at grant + 2 s is still inside
     * the interval (EXECUTING may be reported, COMPLETED may not); one
     * microsecond later the run closes. */
    payload_manager_tick(&pm, 2100000ULL + 2000000ULL, &out);
    CHECK(!completed_for(&out, 801));
    payload_manager_tick(&pm, 2100000ULL + 2000000ULL + 1ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 801, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- Acceptance: the Unit is spent at the START of the interval and the
 * PAYLOAD_RESOURCE report shows the reduced count before the completion
 * status arrives. The client can read the reduced count on any tick inside
 * the interval, before it sees COMPLETED.
 */
static void test_unit_is_spent_at_grant_before_completion_arrives(void)
{
    const uint32_t duration_usec = 3000000u;
    struct pm_emit out;
    pm_setup_with_duration(duration_usec);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 900, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 901, 55, 2100000ULL, &out);

    /* The grant itself carries the reduced count in a PAYLOAD_RESOURCE
     * report: the unit is spent at the start of the interval, not at the
     * end. */
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);

    /* The run is still in progress on a tick inside the interval; the
     * pool is already showing the reduced count. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0,
                          2100000ULL + duration_usec / 2ULL, &out);
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);
    /* The completion has not arrived yet: no COMPLETED under this key. */
    mavlink_payload_operation_status_t s;
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    /* The completion arrives on the first tick past the interval; by then
     * the client has already read the reduced count. */
    payload_manager_tick(&pm, 2100000ULL + duration_usec + 1ULL, &out);
    CHECK(find_status(&out, 901, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- Acceptance: the Function stays ACTIVATING for the interval and
 * reaches its pattern's post-Activation state only at the end. The wire
 * shows ACTIVATING across the interval, not the terminal state at the
 * grant.
 */
static void test_function_stays_activating_until_the_interval_ends(void)
{
    const uint32_t duration_usec = 2000000u;
    struct pm_emit out;
    pm_setup_with_duration(duration_usec);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 950, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 951, 55, 2100000ULL, &out);

    /* Pull the state at several points inside the interval: the Function
     * reads ACTIVATING throughout. */
    const uint64_t probes[] = {
        2100000ULL + 1ULL,
        2100000ULL + duration_usec / 2ULL,
        2100000ULL + duration_usec,
    };
    for (size_t k = 0; k < sizeof(probes) / sizeof(probes[0]); k++) {
        payload_manager_tick(&pm, probes[k], &out);
        inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, probes[k], &out);
        mavlink_payload_state_t st;
        CHECK(find_payload_state(&out, 1, &st));
        CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    }

    /* Past the interval: the Function reaches COMPLETED (the SINGLE pattern
     * on a spent pool). */
    payload_manager_tick(&pm, 2100000ULL + duration_usec + 1ULL, &out);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0,
                          2100000ULL + duration_usec + 1ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
}

/* ---- Acceptance: a duration of zero preserves today's next-tick
 * behaviour: EXECUTING at the grant (no ACCEPTED emitted for a zero row),
 * and the run closes on the first tick after the grant.
 */
static void test_zero_duration_preserves_next_tick_completion(void)
{
    struct pm_emit out;
    cfg_local = pm_config_bomb;
    cfg_local.functions[0].activation_duration_usec = 0u;
    cfg_local.bench_time_scale = 1.0f / 32.0f;
    payload_manager_init(&pm, &cfg_local);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 1000, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 1001, 55, 2100000ULL, &out);
    /* Today's behaviour: the grant answers EXECUTING, not ACCEPTED, so a
     * zero-duration row does not change the observable shape. */
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 1001, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);

    /* The run closes on the next tick, exactly as before. */
    payload_manager_tick(&pm, 2200000ULL, &out);
    CHECK(find_status(&out, 1001, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- Acceptance: the refusal is never reported under a key for which
 * ACCEPTED or EXECUTING has already been reported, and every stage-and-result
 * pair on the wire is one the dialect declares valid. § Processing Order:
 * "REJECTED ... is never reported under a status key for which ACCEPTED or
 * EXECUTING has been reported". military.xml PAYLOAD_OPERATION_STAGE:
 * "A receiver discards a status with any other pair and treats the outcome as
 * unknown".
 */
static bool stage_result_pair_is_valid(uint8_t stage, uint16_t result)
{
    switch (stage) {
    case PAYLOAD_OPERATION_STAGE_RECEIVED:
    case PAYLOAD_OPERATION_STAGE_ACCEPTED:
    case PAYLOAD_OPERATION_STAGE_EXECUTING:
    case PAYLOAD_OPERATION_STAGE_CANCELLING:
        return result == PAYLOAD_OPERATION_RESULT_UNKNOWN;
    case PAYLOAD_OPERATION_STAGE_COMPLETED:
        return result == PAYLOAD_OPERATION_RESULT_SUCCESS ||
               result == PAYLOAD_OPERATION_RESULT_OUTPUT_TOO_LARGE ||
               result == PAYLOAD_OPERATION_RESULT_FAILED;
    case PAYLOAD_OPERATION_STAGE_FAILED:
        return result == PAYLOAD_OPERATION_RESULT_UNKNOWN ||
               result == PAYLOAD_OPERATION_RESULT_FAULT ||
               result == PAYLOAD_OPERATION_RESULT_FAILED ||
               result == PAYLOAD_OPERATION_RESULT_UNAVAILABLE ||
               result == PAYLOAD_OPERATION_RESULT_INHIBITED ||
               result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE;
    case PAYLOAD_OPERATION_STAGE_REJECTED:
        return result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED ||
               result == PAYLOAD_OPERATION_RESULT_INVALID_TARGET ||
               result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE ||
               result == PAYLOAD_OPERATION_RESULT_EXPIRED ||
               result == PAYLOAD_OPERATION_RESULT_INHIBITED ||
               result == PAYLOAD_OPERATION_RESULT_UNAVAILABLE ||
               result == PAYLOAD_OPERATION_RESULT_FAULT ||
               result == PAYLOAD_OPERATION_RESULT_DENIED ||
               result == PAYLOAD_OPERATION_RESULT_INVALID_INPUT ||
               result == PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION ||
               result == PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH ||
               result == PAYLOAD_OPERATION_RESULT_WRONG_STATE ||
               result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL ||
               result == PAYLOAD_OPERATION_RESULT_TEMPORARILY_REJECTED;
    case PAYLOAD_OPERATION_STAGE_CANCELLED:
        return result == PAYLOAD_OPERATION_RESULT_CANCELLED ||
               result == PAYLOAD_OPERATION_RESULT_PREEMPTED;
    case PAYLOAD_OPERATION_STAGE_UNKNOWN:
        return result == PAYLOAD_OPERATION_RESULT_UNKNOWN ||
               result == PAYLOAD_OPERATION_RESULT_DUPLICATE;
    default:
        return false;
    }
}

static void test_only_dialect_valid_stage_result_pairs_are_emitted(void)
{
    const uint32_t duration_usec = 2000000u;
    struct pm_emit out;
    pm_setup_with_duration(duration_usec);

    /* Walk every status this sequence emits and check each pair. The
     * sequence covers the grant, the run and the completion; the refusal
     * cases are covered by the wrong-state activation after completion. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 1100, 55, 2000000ULL, &out);
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out.msgs[i], &s);
        CHECK(stage_result_pair_is_valid(s.stage, s.result));
    }
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 1101, 55, 2100000ULL, &out);
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out.msgs[i], &s);
        CHECK(stage_result_pair_is_valid(s.stage, s.result));
    }
    payload_manager_tick(&pm, 2100000ULL + 500000ULL, &out);
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out.msgs[i], &s);
        CHECK(stage_result_pair_is_valid(s.stage, s.result));
    }
    payload_manager_tick(&pm, 2100000ULL + duration_usec + 1ULL, &out);
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out.msgs[i], &s);
        CHECK(stage_result_pair_is_valid(s.stage, s.result));
    }

    /* A refusal after completion is reported under a fresh key as REJECTED
     * with WRONG_STATE, and never reuses the accepted key's shape. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 1102, 55,
                             2100000ULL + duration_usec + 2ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 1102, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);
    /* The accepted key 1101 is not re-reported under a rejection. */
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_msg_payload_operation_status_decode(&out.msgs[i], &s);
        if (s.request_id == 1101) {
            CHECK(s.stage != PAYLOAD_OPERATION_STAGE_REJECTED);
        }
    }
}

/* ---- A stop that arrives inside the interval preempts the run under its
 * own key with CANCELLED and PREEMPTED, and the Function moves off
 * ACTIVATING. Proves the mechanism is general enough for ticket 08 to
 * extend: the interval is real, and a stop can land inside it.
 */
static void test_stop_inside_the_interval_preempts_the_run(void)
{
    const uint32_t duration_usec = 4000000u;
    struct pm_emit out;
    pm_setup_with_duration(duration_usec);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 1200, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 1201, 55, 2100000ULL, &out);
    /* A deactivate lands one second into the interval. */
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, 1, 1202, 55,
                             2100000ULL + 1000000ULL, &out);

    mavlink_payload_operation_status_t s;
    /* The activation's own key carries the preemption. Dialect:
     * PAYLOAD_OPERATION_STAGE — "CANCELLED carries CANCELLED or PREEMPTED". */
    CHECK(find_status(&out, 1201, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_PREEMPTED);
    /* The deactivate completes under its own key. */
    CHECK(find_status(&out, 1202, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    /* The Function leaves ACTIVATING and lands ARMED (deactivate leaves
     * arming in place). */
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    /* No later COMPLETED arrives under the preempted key: the interval is
     * over for that run. */
    payload_manager_tick(&pm, 2100000ULL + duration_usec + 1ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);
}

int main(void)
{
    test_granted_activation_reports_accepted_executing_completed();
    test_the_completion_reads_the_duration_on_its_own_row();
    test_activation_duration_is_scaled_by_the_bench_knob();
    test_unit_is_spent_at_grant_before_completion_arrives();
    test_function_stays_activating_until_the_interval_ends();
    test_zero_duration_preserves_next_tick_completion();
    test_only_dialect_valid_stage_result_pairs_are_emitted();
    test_stop_inside_the_interval_preempts_the_run();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
