/* What the state report says changed the lifecycle.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound operation requests, commands and ticks in, emitted messages out.
 * Every assertion is on what the core emits — message id, activation state,
 * change_source, the change requester pair, report_sequence — never on
 * internal fields or wire byte counts.
 *
 * The clause: deps/mavlink-military/docs/en/services/generic_payload.md
 * § Operations — "PAYLOAD_STATE carries change_source and the requester of
 * the most recent lifecycle change, so every Client can see, when the Payload
 * Manager observes the cause, whether a request, and whose, a bound service,
 * vehicle or Payload Manager policy, an outside input, or the function itself
 * caused it". The permitted sources are the dialect's
 * PAYLOAD_CHANGE_SOURCE: UNKNOWN 0, REQUEST 15, BOUND_SERVICE 51, FUNCTION 60,
 * EXTERNAL_INPUT 85, POLICY 90; the change requester pair is 0 unless a
 * request or a known bound-service action is behind the change.
 *
 * § Report Renewal and Display is the other half: a renewal re-sends the
 * state it is keeping current, so it repeats the cause of that change rather
 * than inventing a fresh one.
 */
#include "pm_test_helpers.h"

static struct pm_emit out;
static struct pm_config cfg_local;

/* Three Clients on the one bench link, told apart by component id alone: the
 * system id the shared harness injects is the same for all three. */
#define CLIENT_A_COMPONENT_ID 190
#define CLIENT_B_COMPONENT_ID 191
#define CLIENT_C_COMPONENT_ID 192
#define TEST_CHANGE_SESSION   77

/* Count emitted PAYLOAD_STATE reports for one Function. */
static uint8_t emit_count_state_for_function(const struct pm_emit *o,
                                             uint16_t function_id)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < o->count; i++) {
        if (o->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(&o->msgs[i], &st);
        if (st.function_id == function_id) {
            n++;
        }
    }
    return n;
}

static bool find_status(const struct pm_emit *o, uint32_t request_id,
                        mavlink_payload_operation_status_t *s)
{
    for (uint8_t i = 0; i < o->count; i++) {
        if (o->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_msg_payload_operation_status_decode(&o->msgs[i], s);
        if (s->request_id == request_id) {
            return true;
        }
    }
    return false;
}

/* One-shot pull of PAYLOAD_STATE for one Function, so the test can read the
 * cause the manager is holding without waiting on a renewal. */
static void pull_state(uint16_t function_id, uint64_t now_usec)
{
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, function_id, 0,
                          now_usec, &out);
}

/* The bomb as configured for these cases: the arm-delay window is closed so
 * an Activation does not refuse the next arm, and the Function's Activation
 * duration is set when the case wants a run that occupies real time. */
static void bomb_setup(uint32_t activation_duration_usec)
{
    cfg_local = pm_config_bomb;
    cfg_local.functions[0].activation_duration_usec = activation_duration_usec;
    cfg_local.safe_separation_duration_usec = 0;
    payload_manager_init(&pm, &cfg_local);
}

/* A Function that has not moved since boot reports no cause: UNKNOWN with
 * the change requester pair 0, as PAYLOAD_CHANGE_SOURCE_UNKNOWN says of a
 * change nobody has observed in the current instance epoch. */
static void test_boot_state_names_no_cause(void)
{
    bomb_setup(0);

    pull_state(1, 1000000ULL);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_UNKNOWN);
    CHECK(st.change_requester_system_id == 0);
    CHECK(st.change_requester_component_id == 0);
}

/* An arming a request caused reports REQUEST together with that request's
 * requester system and component ids. */
static void test_arming_request_names_request_and_its_requester(void)
{
    bomb_setup(0);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                501, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(st.change_requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(st.change_requester_component_id == CLIENT_A_COMPONENT_ID);
}

/* One Client arms, another activates: the two state reports name their own
 * requester, so a Client can tell its own act from the other's on the wire. */
static void test_arm_and_activation_from_two_clients_are_distinguishable(void)
{
    bomb_setup(0);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                511, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    mavlink_payload_state_t armed;
    CHECK(find_payload_state(&out, 1, &armed));
    CHECK(armed.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(armed.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(armed.change_requester_component_id == CLIENT_A_COMPONENT_ID);

    inject_operation_request_as(CLIENT_B_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 512, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2500000ULL, &out);
    mavlink_payload_state_t activating;
    CHECK(find_payload_state(&out, 1, &activating));
    CHECK(activating.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    CHECK(activating.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(activating.change_requester_component_id == CLIENT_B_COMPONENT_ID);
    /* Not the first requester seen since boot, which is what a shared field
     * left set by the arm would have said. */
    CHECK(activating.change_requester_component_id !=
          armed.change_requester_component_id);
}

/* The state an Activation run ends in was made in carrying out the request
 * that granted it, so it keeps that request as its source — § Operations and
 * PAYLOAD_CHANGE_SOURCE: "Every change made in carrying out an accepted
 * request ... keeps that request or action as its source, including the
 * device's report that ends the transition ... or the state after
 * ACTIVATING". The run occupies a configured interval here so the grant, the
 * run and its end are three separate reads. */
static void test_activation_completion_keeps_the_request_that_granted_it(void)
{
    bomb_setup(1000000);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                521, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    inject_operation_request_as(CLIENT_B_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 522, TEST_CHANGE_SESSION, pm.instance_epoch,
                                3000000ULL, &out);
    mavlink_payload_state_t grant;
    CHECK(find_payload_state(&out, 1, &grant));
    CHECK(grant.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    CHECK(grant.change_requester_component_id == CLIENT_B_COMPONENT_ID);

    /* Inside the interval the run is still ACTIVATING: the report on the wire
     * is the renewal of that state, so it carries the grant's cause. */
    payload_manager_tick(&pm, 3600000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    mavlink_payload_state_t running;
    CHECK(find_payload_state(&out, 1, &running));
    CHECK(running.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    CHECK(running.change_requester_component_id == CLIENT_B_COMPONENT_ID);
    mavlink_payload_operation_status_t status;
    CHECK(find_status(&out, 522, &status));
    CHECK(status.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    /* The run ends on the first tick past its interval: the Function is spent
     * and reports COMPLETED, still under the request that granted the run. */
    payload_manager_tick(&pm, 4100000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    mavlink_payload_state_t done;
    CHECK(find_payload_state(&out, 1, &done));
    CHECK(done.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    CHECK(done.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(done.change_requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(done.change_requester_component_id == CLIENT_B_COMPONENT_ID);
    CHECK(done.report_sequence == running.report_sequence + 1);
}

/* A stop is a request too: the state it moves the Function to names the
 * stop's requester. The pre-emption reporting that already conforms is read
 * in the same batch and is unchanged: CANCELLED with PREEMPTED, naming the
 * stopper and the preempting change source. */
static void test_stop_names_its_stopper_and_preemption_still_reads(void)
{
    bomb_setup(1000000);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                531, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    inject_operation_request_as(CLIENT_B_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 532, TEST_CHANGE_SESSION, pm.instance_epoch,
                                3000000ULL, &out);
    inject_operation_request_as(CLIENT_C_COMPONENT_ID, PAYLOAD_OPERATION_DISARM,
                                1, 533, TEST_CHANGE_SESSION, pm.instance_epoch,
                                3500000ULL, &out);

    mavlink_payload_state_t stopped;
    CHECK(find_payload_state(&out, 1, &stopped));
    CHECK(stopped.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(stopped.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(stopped.change_requester_component_id == CLIENT_C_COMPONENT_ID);

    mavlink_payload_operation_status_t preempted;
    CHECK(find_status(&out, 532, &preempted));
    CHECK(preempted.stage == PAYLOAD_OPERATION_STAGE_CANCELLED);
    CHECK(preempted.result == PAYLOAD_OPERATION_RESULT_PREEMPTED);
    CHECK(preempted.preempting_change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(preempted.preempting_component_id == CLIENT_C_COMPONENT_ID);
}

/* A request that changes no state notes no cause: the report still names the
 * request that last actually moved the Function, not the one that arrived
 * most recently. */
static void test_request_that_changes_no_state_keeps_the_earlier_cause(void)
{
    bomb_setup(0);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                541, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    /* Arming an already-armed Function succeeds where it stands and moves
     * nothing, so it puts no state report on the wire. */
    inject_operation_request_as(CLIENT_B_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                542, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);
    mavlink_payload_operation_status_t status;
    CHECK(find_status(&out, 542, &status));
    CHECK(status.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(status.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    pull_state(1, 2600000ULL);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(st.change_requester_component_id == CLIENT_A_COMPONENT_ID);
}

/* A Replenishment lifting a spent Function is the manager's own act, not a
 * request: the report names POLICY and carries no requester, rather than the
 * stale ids of whichever request last happened to arrive. */
static void test_replenishment_lift_names_policy_with_no_requester(void)
{
    bomb_setup(0);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                551, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 552, TEST_CHANGE_SESSION, pm.instance_epoch,
                                3000000ULL, &out);
    /* The one-unit store is spent: the run ends with the Function COMPLETED,
     * still under the request that granted it. */
    payload_manager_tick(&pm, 3500000ULL, &out);
    mavlink_payload_state_t spent;
    CHECK(find_payload_state(&out, 1, &spent));
    CHECK(spent.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    CHECK(spent.change_requester_component_id == CLIENT_A_COMPONENT_ID);

    /* The board reports a fresh store, which is what replenishes a spent
     * Function; the next tick lifts it back to its safe state. */
    cfg_local.resource_replenishment_epoch = 2;
    payload_manager_tick(&pm, 4000000ULL, &out);

    pull_state(1, 4000001ULL);
    mavlink_payload_state_t lifted;
    CHECK(find_payload_state(&out, 1, &lifted));
    CHECK(lifted.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(lifted.change_source == PAYLOAD_CHANGE_SOURCE_POLICY);
    CHECK(lifted.change_requester_system_id == 0);
    CHECK(lifted.change_requester_component_id == 0);
}

/* An Instance restart is the manager's own act as well: the new Instance
 * boots its Functions disarmed on policy, and the cause the previous
 * Instance's arming left behind does not ride across the epoch change. */
static void test_instance_restart_names_policy_with_no_requester(void)
{
    bomb_setup(0);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                561, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    payload_manager_restart_instance(&pm, 3000000ULL, &out);

    pull_state(1, 3000001ULL);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_POLICY);
    CHECK(st.change_requester_system_id == 0);
    CHECK(st.change_requester_component_id == 0);
}

/* The renewal duty re-sends the state it is keeping current: the report it
 * puts on the wire later repeats the cause of that change, with the same
 * requester, and never a fresh one (§ Report Renewal and Display). */
static void test_renewal_repeats_the_cause_of_the_state_it_renews(void)
{
    bomb_setup(0);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                571, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    mavlink_payload_state_t change;
    CHECK(find_payload_state(&out, 1, &change));

    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    mavlink_payload_state_t renewal;
    CHECK(find_payload_state(&out, 1, &renewal));
    CHECK(renewal.activation_state == change.activation_state);
    CHECK(renewal.report_sequence == change.report_sequence + 1);
    CHECK(renewal.change_source == change.change_source);
    CHECK(renewal.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(renewal.change_requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(renewal.change_requester_component_id == CLIENT_A_COMPONENT_ID);

    /* A second renewal, past where a request-driven cause would have been
     * superseded by anything else on the link, still names the arming. */
    payload_manager_tick(&pm, 3000000ULL, &out);
    mavlink_payload_state_t again;
    CHECK(find_payload_state(&out, 1, &again));
    CHECK(again.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(again.change_requester_component_id == CLIENT_A_COMPONENT_ID);
}

/* A fault moves the health and availability axes, not the lifecycle, so the
 * state report it drives keeps naming the last thing that actually moved the
 * Function — it does not invent a cause of its own. */
static void test_fault_report_keeps_the_last_lifecycle_cause(void)
{
    cfg_local = pm_config_bomb;
    cfg_local.fault_profile = PM_FAULT_PROFILE_SELF_CLEARING;
    cfg_local.fault_seed = 12345;
    /* A fixed gap and a fixed hold, so the strike and the clear land on the
     * ticks this test walks to rather than on whatever a range drew. */
    cfg_local.fault_gap_min_usec = 600000;
    cfg_local.fault_gap_max_usec = 600000;
    cfg_local.fault_clear_hold_usec = 400000;
    cfg_local.safe_separation_duration_usec = 0;
    payload_manager_init(&pm, &cfg_local);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                581, TEST_CHANGE_SESSION, pm.instance_epoch,
                                1000000ULL, &out);

    /* The timer arms on the first tick it is given: 2000000 + 600000 lands
     * the strike, which moves the axes and reports every Function. */
    payload_manager_tick(&pm, 2000000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);
    mavlink_payload_state_t sick;
    CHECK(find_payload_state(&out, 1, &sick));
    CHECK(sick.health == PAYLOAD_HEALTH_DEGRADED);
    CHECK(sick.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(sick.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(sick.change_requester_component_id == CLIENT_A_COMPONENT_ID);

    /* The clear is a change on the same two axes and the same story: still
     * the arming's cause, still the arming's requester. */
    payload_manager_tick(&pm, 3000000ULL, &out);
    mavlink_payload_state_t well_again;
    CHECK(find_payload_state(&out, 1, &well_again));
    CHECK(well_again.health == PAYLOAD_HEALTH_NOMINAL);
    CHECK(well_again.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(well_again.change_requester_component_id == CLIENT_A_COMPONENT_ID);
}

/* A plain disarm is its own request's work: the disarmed state names the
 * Client that sent it, not the one that armed the Function. */
static void test_disarming_request_names_its_own_requester(void)
{
    bomb_setup(0);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                591, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    inject_operation_request_as(CLIENT_B_COMPONENT_ID, PAYLOAD_OPERATION_DISARM,
                                1, 592, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2500000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(st.change_requester_component_id == CLIENT_B_COMPONENT_ID);
}

/* The other stop: a Deactivate from a third Client leaves the Function armed
 * and names that Client, with the run it ended reported as PREEMPTED. */
static void test_deactivate_stop_names_its_stopper_and_keeps_arming(void)
{
    bomb_setup(1000000);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                601, TEST_CHANGE_SESSION, pm.instance_epoch,
                                2000000ULL, &out);
    inject_operation_request_as(CLIENT_B_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 602, TEST_CHANGE_SESSION, pm.instance_epoch,
                                3000000ULL, &out);
    inject_operation_request_as(CLIENT_C_COMPONENT_ID,
                                PAYLOAD_OPERATION_DEACTIVATE, 1, 603,
                                TEST_CHANGE_SESSION, pm.instance_epoch,
                                3500000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(st.change_requester_component_id == CLIENT_C_COMPONENT_ID);
    mavlink_payload_operation_status_t preempted;
    CHECK(find_status(&out, 602, &preempted));
    CHECK(preempted.stage == PAYLOAD_OPERATION_STAGE_CANCELLED);
    CHECK(preempted.result == PAYLOAD_OPERATION_RESULT_PREEMPTED);
    CHECK(preempted.preempting_change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(preempted.preempting_component_id == CLIENT_C_COMPONENT_ID);
}

int main(void)
{
    test_boot_state_names_no_cause();
    test_arming_request_names_request_and_its_requester();
    test_arm_and_activation_from_two_clients_are_distinguishable();
    test_activation_completion_keeps_the_request_that_granted_it();
    test_stop_names_its_stopper_and_preemption_still_reads();
    test_request_that_changes_no_state_keeps_the_earlier_cause();
    test_replenishment_lift_names_policy_with_no_requester();
    test_instance_restart_names_policy_with_no_requester();
    test_renewal_repeats_the_cause_of_the_state_it_renews();
    test_fault_report_keeps_the_last_lifecycle_cause();
    test_disarming_request_names_its_own_requester();
    test_deactivate_stop_names_its_stopper_and_keeps_arming();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
