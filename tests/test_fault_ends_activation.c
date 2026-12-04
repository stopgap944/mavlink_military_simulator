/* A fault can end an Activation.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound operation requests and ticks in, emitted messages out. Every
 * assertion is on what the core emits — message id, stage, result, selector
 * fields, change_source — never on internal fields or wire byte counts.
 *
 * The clause: deps/mavlink-military/docs/en/services/generic_payload.md
 * § Operations: "One that a fault ends reports FAILED with FAULT." The
 * generated dialect header declares that pair valid
 * (military.h PAYLOAD_OPERATION_STAGE: "FAILED carries UNKNOWN, FAULT,
 * FAILED, UNAVAILABLE, INHIBITED, or PAYLOAD_OPERATION_RESULT_STALE_INSTANCE
 * [...] A receiver discards a status with any other pair and treats the
 * outcome as unknown"), and PAYLOAD_OPERATION_RESULT_FAULT says it is the
 * result for a fault that "prevented or terminated the operation".
 *
 * The fault lands inside the Activation interval by construction, not by
 * luck: the seeded fault timer draws its gap from the closed range on the
 * payload row, and a max equal to the min is a fixed delay — so the strike
 * lands exactly FIRST_TICK_USEC + FAULT_GAP_USEC after the first tick, which
 * this file places strictly between the grant and the end of a run whose
 * duration is its own number. Mutation check: change FAULT_GAP_USEC to
 * 6000000 (strike past the interval end) and the suite goes red — the
 * assertions read the configured numbers, not a wait they invented.
 */
#include "pm_test_helpers.h"

#define FIRST_TICK_USEC   1000000ULL
#define ARM_AT_USEC       1050000ULL
#define GRANT_AT_USEC     1100000ULL
#define RUN_DURATION_USEC 4000000ULL
#define FAULT_GAP_USEC    2000000ULL
#define FAULT_SEED        20261204u
#define STRIKE_AT_USEC    (FIRST_TICK_USEC + FAULT_GAP_USEC)

static struct pm_config cfg_local;

/* The bomb row with a real Activation interval and a fixed fault gap: the
 * closed range with max equal to min is the scripted single strike the
 * fault-injection suite already uses, so the landing time is arithmetic, not
 * a draw. */
static void fault_run_setup(uint8_t profile, uint32_t duration_usec,
                            uint32_t gap_usec, uint32_t clear_hold_usec)
{
    cfg_local = pm_config_bomb;
    cfg_local.functions[0].activation_duration_usec = duration_usec;
    cfg_local.safe_separation_duration_usec = 0;
    cfg_local.fault_profile = profile;
    cfg_local.fault_seed = FAULT_SEED;
    cfg_local.fault_gap_min_usec = gap_usec;
    cfg_local.fault_gap_max_usec = gap_usec;
    cfg_local.fault_clear_hold_usec = clear_hold_usec;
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

/* A Fail-safe that lands inside the interval ends the run as a failure:
 * FAILED with FAULT under the activation's own key, the state report that
 * follows carrying the fault's health reading, the spent Unit not returned,
 * and the Fail-safe refusing new operations exactly as it already did. */
static void test_fail_safe_mid_run_ends_activation_failed_with_fault(void)
{
    struct pm_emit out;
    fault_run_setup(PM_FAULT_PROFILE_FAIL_SAFE, (uint32_t)RUN_DURATION_USEC,
                    (uint32_t)FAULT_GAP_USEC, 0u);

    payload_manager_tick(&pm, FIRST_TICK_USEC, &out); /* arms the seeded timer */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 400, 77, ARM_AT_USEC, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 401, 77, GRANT_AT_USEC, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 401, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);

    /* Construction, stated rather than trusted: with the gap fixed the
     * strike lands at STRIKE_AT_USEC, strictly between the grant and the
     * end of the configured interval. */
    CHECK(STRIKE_AT_USEC > GRANT_AT_USEC);
    CHECK(STRIKE_AT_USEC < GRANT_AT_USEC + RUN_DURATION_USEC);

    /* A tick inside the interval, before the strike: EXECUTING under the
     * key, so the run is demonstrably in progress when the fault lands. */
    payload_manager_tick(&pm, GRANT_AT_USEC + 500000ULL, &out);
    CHECK(find_status(&out, 401, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    /* The strike tick: the run ends as a failure under its own key.
     * § Operations: "One that a fault ends reports FAILED with FAULT". */
    payload_manager_tick(&pm, STRIKE_AT_USEC, &out);
    CHECK(find_status(&out, 401, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_FAILED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_FAULT);
    CHECK(s.result_time_usec == STRIKE_AT_USEC);

    /* The state report that follows the failure carries the fault's health
     * reading; the Function left ACTIVATING for COMPLETED — the SINGLE
     * pattern on a spent pool — and the cause named is the payload's own
     * fault: PAYLOAD_CHANGE_SOURCE_FUNCTION with requester pair 0, through
     * the one change-source path the manager already has. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0,
                          STRIKE_AT_USEC + 1ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.health == PAYLOAD_HEALTH_FAULT);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_UNAVAILABLE);
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_FUNCTION);
    CHECK(st.change_requester_system_id == 0);
    CHECK(st.change_requester_component_id == 0);

    /* The Unit spent at the start of the interval is not returned by the
     * failure: the pool still reads the row's capacity minus the one burst,
     * EXHAUSTED. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0,
                          STRIKE_AT_USEC + 2ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == pm_config_bomb.resource_capacity - 1u);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);

    /* Past the interval end: no COMPLETED ever arrives under the failed key. */
    payload_manager_tick(&pm, GRANT_AT_USEC + RUN_DURATION_USEC + 1ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    /* Operations requested afterwards are refused while the Fail-safe
     * holds, exactly as they are today: REJECTED with INHIBITED, the
     * fault's own record filed beside the answer, and the restart still
     * owed. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 402, 77,
                             STRIKE_AT_USEC + 100000ULL, &out);
    CHECK(find_status(&out, 402, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INHIBITED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 1);
    CHECK(payload_manager_needs_restart(&pm));
}

/* The same ending under the self-clearing class: the health reading the
 * following state report carries is that class's DEGRADED, and when the
 * fault expires on its own timer the failure stands — nothing reopens the
 * finished key. */
static void test_self_clearing_fault_mid_run_reports_degraded_then_clears(void)
{
    const uint32_t hold_usec = 1000000u;
    struct pm_emit out;
    fault_run_setup(PM_FAULT_PROFILE_SELF_CLEARING, (uint32_t)RUN_DURATION_USEC,
                    (uint32_t)FAULT_GAP_USEC, hold_usec);

    payload_manager_tick(&pm, FIRST_TICK_USEC, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 410, 77, ARM_AT_USEC, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 411, 77, GRANT_AT_USEC, &out);

    payload_manager_tick(&pm, STRIKE_AT_USEC, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 411, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_FAILED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_FAULT);

    /* The fault's own health reading: a self-clearing strike reads DEGRADED
     * while it holds, not the Fail-safe's FAULT. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0,
                          STRIKE_AT_USEC + 1ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.health == PAYLOAD_HEALTH_DEGRADED);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_UNAVAILABLE);
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);

    /* It expires on its own timer — only ticks were injected — and the
     * failure stands: the Function stays COMPLETED, which only a
     * Replenishment leaves, and no status reopens the failed key. */
    uint64_t cleared_at = STRIKE_AT_USEC + hold_usec;
    payload_manager_tick(&pm, cleared_at, &out);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, cleared_at + 1ULL, &out);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.health == PAYLOAD_HEALTH_NOMINAL);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_AVAILABLE);
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);

    payload_manager_tick(&pm, cleared_at + 2ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);
}

/* The negative case: a strike that lands after a run has completed must not
 * fabricate a failure for the request that already completed. The finished
 * key keeps its recorded outcome through the fault and its replay. */
static void test_fault_between_activations_invents_no_failure(void)
{
    const uint32_t short_duration_usec = 1000000u;
    const uint32_t gap_usec = 3000000u; /* strike at 4 s, after the run closed */
    struct pm_emit out;
    fault_run_setup(PM_FAULT_PROFILE_FAIL_SAFE, short_duration_usec, gap_usec, 0u);

    payload_manager_tick(&pm, FIRST_TICK_USEC, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 420, 77, ARM_AT_USEC, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 421, 77, GRANT_AT_USEC, &out);

    /* The run closes COMPLETED with SUCCESS on the first tick strictly later
     * than grant + 1 s — well before the strike. */
    uint64_t done_at = GRANT_AT_USEC + short_duration_usec + 1ULL;
    payload_manager_tick(&pm, done_at, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 421, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    /* The strike lands between Activations: nothing is emitted for the
     * finished request on the strike tick. */
    payload_manager_tick(&pm, FIRST_TICK_USEC + gap_usec, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    /* The finished request, read again after the fault, still answers its
     * recorded outcome at its original time: no FAILED was fabricated. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 421, 77,
                             FIRST_TICK_USEC + gap_usec + 100000ULL, &out);
    CHECK(find_status(&out, 421, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.result_time_usec == done_at);
}

int main(void)
{
    test_fail_safe_mid_run_ends_activation_failed_with_fault();
    test_self_clearing_fault_mid_run_reports_degraded_then_clears();
    test_fault_between_activations_invents_no_failure();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
