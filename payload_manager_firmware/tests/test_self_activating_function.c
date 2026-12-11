/* A Self-activating Function activates on its own.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound operation requests and ticks in, emitted messages out. Every
 * assertion is on what the core emits — message id, activation state,
 * change_source, the change requester pair, self_activation, report_sequence —
 * never on internal fields or wire byte counts. Nothing sleeps: the injected
 * clock is the instrument for the detection wait and for the run it opens.
 *
 * The clauses: deps/mavlink-military/docs/en/services/generic_payload.md
 * § Operations — "For a function whose PAYLOAD_CAPABILITY_FLAGS include
 * SELF_ACTIVATING, PAYLOAD_STATE.self_activation says whether it may activate
 * without a further request in its current state" — and "PAYLOAD_STATE carries
 * change_source and the requester of the most recent lifecycle change, so every
 * Client can see ... whether a request, and whose, ... or the function itself
 * caused it". PAYLOAD_CHANGE_SOURCE gives FUNCTION for a change the function
 * "started ... by itself, for example on a condition it detects ... and not in
 * carrying out a request", with the change requester pair 0.
 * § Report Renewal and Display is the currency half: the manager keeps a
 * function's PAYLOAD_STATE current while "it advertises SELF_ACTIVATING, in any
 * state", and "renewals come from the reserve ... not from a stream rule".
 *
 * Which Function demonstrates it, and why: the bomb's second Function, function
 * id 2, `proximity`, which has advertised PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING
 * since the row was written. The row therefore already promised a behaviour the
 * simulator never showed; a Client reading the flag had no way to check it was
 * being told the truth. Adding a Function of our own would have left that
 * promise unkept on the one row that makes it. Per ADR-0004 `proximity` is a
 * Function of its own with its own arming, so its own act moves nothing on
 * `command-detonate` — which these cases also read on the wire.
 *
 * The cost, recorded: an unrequested state change can now happen on the bomb
 * row where previously only a request moved it, and the one store the two bomb
 * Functions share is what it spends.
 */
#include "pm_test_helpers.h"

#define SELF_SESSION        77
#define SELF_FUNCTION       2u
#define SELF_INDEX          1u
#define CLIENT_A_COMPONENT_ID 190
#define CLIENT_B_COMPONENT_ID 191

/* The detection wait the shipped row carries, read off that row rather than
 * repeated as a literal here: the walk below is against the configured number,
 * so changing the row moves the expectation with it. */
#define SELF_DELAY_USEC \
    ((uint64_t)pm_config_bomb.functions[SELF_INDEX].self_activation_delay_usec)

static struct pm_config cfg_local;

/* ---- emit-collection readers ---- */

/* The number of PAYLOAD_STATE reports for one Function in this batch. */
static uint8_t state_count_for(const struct pm_emit *o, uint16_t function_id)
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

/* True when any PAYLOAD_STATE report for this Function in this batch reads the
 * given ladder position. Every frame is scanned, so a batch that reported the
 * Function twice cannot hide one reading. */
static bool state_reports(const struct pm_emit *o, uint16_t function_id,
                          uint8_t activation_state)
{
    for (uint8_t i = 0; i < o->count; i++) {
        if (o->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(&o->msgs[i], &st);
        if (st.function_id == function_id &&
            st.activation_state == activation_state) {
            return true;
        }
    }
    return false;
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

/* The PAYLOAD_RESOURCE report for the payload's one pool, as filed under this
 * Function; the client deduplicates on resource id, so which of the
 * resource-capable Functions it is filed under does not change the reading. */
static bool find_resource(const struct pm_emit *o, mavlink_payload_resource_t *r)
{
    for (uint8_t i = 0; i < o->count; i++) {
        if (o->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_RESOURCE) {
            continue;
        }
        mavlink_msg_payload_resource_decode(&o->msgs[i], r);
        return true;
    }
    return false;
}

/* ---- The bomb row, as shipped, with the arm delay closed so it does not
 * shape these assertions (as the duration, continuous and indefinite suites
 * do). The detection wait and the Activation duration are left as the row
 * carries them unless a case says otherwise. ---- */
static void bomb_setup(void)
{
    cfg_local = pm_config_bomb;
    cfg_local.safe_separation_duration_usec = 0;
    payload_manager_init(&pm, &cfg_local);
}

/* Acceptance: "A Function marked Self-activating acts while armed with no
 * request from any Client" and "The state change it causes reports a change
 * source naming the Function itself, not the Client that armed it".
 *
 * Client A arms `proximity` and then does nothing at all: no ACTIVATE, no
 * command, no rule. The injected clock walks to the row's own detection wait,
 * and the Function moves onto ACTIVATING by itself, reported under
 * PAYLOAD_CHANGE_SOURCE_FUNCTION with the change requester pair 0 — not
 * Client A's ids. No PAYLOAD_OPERATION_STATUS goes out at any point, because
 * no request is outstanding to answer. */
static void test_armed_function_acts_with_no_request_at_all(void)
{
    struct pm_emit out;
    bomb_setup();

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM,
                                SELF_FUNCTION, 701, SELF_SESSION,
                                pm.instance_epoch, 2000000ULL, &out);
    mavlink_payload_state_t armed;
    CHECK(find_payload_state(&out, SELF_FUNCTION, &armed));
    CHECK(armed.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(armed.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(armed.change_requester_component_id == CLIENT_A_COMPONENT_ID);

    /* Up to one tick short of the row's wait the Function has not moved: the
     * only reports for it are the renewals of the armed state. */
    bool moved_early = false;
    for (uint64_t t = 2500000ULL; t < 2000000ULL + SELF_DELAY_USEC;
         t += 500000ULL) {
        payload_manager_tick(&pm, t, &out);
        moved_early |= state_reports(&out, SELF_FUNCTION,
                                     PAYLOAD_ACTIVATION_STATE_ACTIVATING);
        CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);
    }
    CHECK(moved_early == false);

    /* The wait is up: the Function activates on its own account. */
    payload_manager_tick(&pm, 2000000ULL + SELF_DELAY_USEC, &out);
    CHECK(state_count_for(&out, SELF_FUNCTION) == 1);
    mavlink_payload_state_t self_act;
    CHECK(find_payload_state(&out, SELF_FUNCTION, &self_act));
    CHECK(self_act.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    CHECK(self_act.change_source == PAYLOAD_CHANGE_SOURCE_FUNCTION);
    CHECK(self_act.change_requester_system_id == 0);
    CHECK(self_act.change_requester_component_id == 0);
    /* Nothing to answer: the act is not an operation anyone requested. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    /* The run closes on the next tick — the shipped row gives this Function a
     * zero Activation duration — and the state it lands in is still its own
     * doing: FUNCTION with the requester pair 0, one store spent. */
    payload_manager_tick(&pm, 2000000ULL + SELF_DELAY_USEC + 100000ULL, &out);
    CHECK(state_count_for(&out, SELF_FUNCTION) == 1);
    mavlink_payload_state_t spent;
    CHECK(find_payload_state(&out, SELF_FUNCTION, &spent));
    CHECK(spent.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    CHECK(spent.change_source == PAYLOAD_CHANGE_SOURCE_FUNCTION);
    CHECK(spent.change_requester_system_id == 0);
    CHECK(spent.change_requester_component_id == 0);
}

/* Acceptance: "The self-activation field says whether the Function may act
 * without a further request in the state it is in".
 *
 * The field is a statement about the state, not an echo of the capability
 * flag: PAYLOAD_SELF_ACTIVATION's DISABLED entry covers a function that "does
 * not activate in its current state without a request, for example while it is
 * DISARMED", and PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING's entry says the act
 * comes "from ARMED, or from INACTIVE if it cannot be armed". So `proximity`,
 * which advertises the flag, says DISABLED at boot, ENABLED once armed, and
 * DISABLED again once it has spent itself; the flag alone is still read off
 * PAYLOAD_INFO, unchanged. */
static void test_self_activation_field_follows_the_state(void)
{
    struct pm_emit out;
    bomb_setup();

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, SELF_FUNCTION, 0,
                          1000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, SELF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_DISABLED);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM,
                                SELF_FUNCTION, 711, SELF_SESSION,
                                pm.instance_epoch, 2000000ULL, &out);
    CHECK(find_payload_state(&out, SELF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_ENABLED);

    /* The act itself: ACTIVATING is not a state it may start an act from, so
     * the report of the act says DISABLED while the run holds. */
    payload_manager_tick(&pm, 2000000ULL + SELF_DELAY_USEC, &out);
    CHECK(find_payload_state(&out, SELF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_DISABLED);

    /* And the Function does not advertise the flag for the field: PAYLOAD_INFO
     * still says SELF_ACTIVATING while the field says DISABLED, because the
     * flag declares the behaviour and the field reports this state. */
    payload_manager_tick(&pm, 2000000ULL + SELF_DELAY_USEC + 100000ULL, &out);
    CHECK(find_payload_state(&out, SELF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_DISABLED);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INFO, SELF_FUNCTION, 0,
                          22000000ULL, &out);
    mavlink_payload_info_t info;
    CHECK(find_payload_info(&out, SELF_FUNCTION, &info));
    CHECK((info.capability_flags & PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING) != 0);
}

/* Acceptance: "Its state is kept renewed while it is Self-activating, whether
 * or not the Client installed a rule".
 *
 * § Report Renewal and Display keeps a function's PAYLOAD_STATE current while
 * it is in any of three conditions, and the third is "it advertises
 * SELF_ACTIVATING, in any state" — so the three-validity-period tail that ends
 * the duty for an ordinary Function does not end it for this one, and it does
 * not end in a state that is not live either. Renewals come from the reserve
 * and "suspending, removing, or losing a rule never stops them", so no rule is
 * installed anywhere in this case.
 *
 * The contrast is read on the same ticks: `command-detonate`, disarmed at the
 * same moment on the same row, has run out of its tail and goes quiet, while
 * `proximity` is still reporting. */
static void test_self_activating_state_is_kept_current_with_no_rule(void)
{
    struct pm_emit out;
    bomb_setup();

    for (uint16_t f = 1; f <= 2; f++) {
        inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM,
                                    f, (uint32_t)(730 + f), SELF_SESSION,
                                    pm.instance_epoch, 2000000ULL, &out);
        inject_operation_request_as(CLIENT_A_COMPONENT_ID,
                                    PAYLOAD_OPERATION_DISARM, f,
                                    (uint32_t)(740 + f), SELF_SESSION,
                                    pm.instance_epoch, 3000000ULL, &out);
        CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 1);
    }

    /* One tick well past the three-period tail (3 000 000 + 3 000 000): the
     * Function that does not advertise SELF_ACTIVATING is quiet, the one that
     * does is still renewing the disarmed state, and nothing on the link asked
     * for it. */
    payload_manager_tick(&pm, 10000000ULL, &out);
    CHECK(state_count_for(&out, 1) == 0);
    CHECK(state_count_for(&out, SELF_FUNCTION) == 1);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, SELF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_DISABLED);

    /* Still on the row's own half-validity cadence: inside it nothing, at it
     * one report. */
    payload_manager_tick(&pm, 10200000ULL, &out);
    CHECK(state_count_for(&out, SELF_FUNCTION) == 0);
    payload_manager_tick(&pm, 10500000ULL, &out);
    CHECK(state_count_for(&out, SELF_FUNCTION) == 1);
}

/* Acceptance: "Its own act consumes a Unit the same way a requested Activation
 * does, and the resource report shows it".
 *
 * § Operations gives the resource column of the activation-pattern table for a
 * single-use Function: the spent unit reads EXHAUSTED with a count of 0, and it
 * is the count that shows a unit has gone. The act nobody asked for pays into
 * the same one pool the payload has: no separate allowance, and the other
 * Function on the row feels it. */
static void test_its_own_act_spends_a_unit_and_reports_the_pool(void)
{
    struct pm_emit out;
    bomb_setup();
    mavlink_payload_resource_t r;

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, SELF_FUNCTION, 0,
                          1000000ULL, &out);
    CHECK(find_resource(&out, &r));
    CHECK(r.remaining_count == 1);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_AVAILABLE);

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM,
                                SELF_FUNCTION, 751, SELF_SESSION,
                                pm.instance_epoch, 2000000ULL, &out);

    /* Arming spends nothing, and neither does waiting: inside the detection
     * wait the pool is still untouched and no pool report goes out. */
    payload_manager_tick(&pm, 6500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    /* The act pays for itself: one Unit gone, the pool EXHAUSTED at 0, filed
     * beside the state report that says the Function did it. */
    payload_manager_tick(&pm, 2000000ULL + SELF_DELAY_USEC, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 1);
    CHECK(find_resource(&out, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);
    CHECK(r.capacity == pm_config_bomb.resource_capacity);
    CHECK(r.resource_id == pm_config_bomb.resource_id);

    /* The shared pool is the cost the row pays for a self-activating Function:
     * command-detonate is now an armed-with-nothing-to-activate Function, the
     * same refusal a requested Activation gets when the store is gone. */
    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                752, SELF_SESSION, pm.instance_epoch,
                                21000000ULL, &out);
    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 753, SELF_SESSION, pm.instance_epoch,
                                21100000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 753, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);
    CHECK(find_resource(&out, &r));
    CHECK(r.remaining_count == 0);
}

/* Acceptance: "The state change it causes reports a change source naming the
 * Function itself, not the Client that armed it" — proven where it would do
 * most damage if it were wrong: after the act, on a later read, with Client A
 * the only requester the payload has ever seen this Instance. A report that
 * carried the arming's ids would blame A for a detonation A never asked for. */
static void test_the_act_does_not_blame_the_client_that_armed_it(void)
{
    struct pm_emit out;
    bomb_setup();

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM,
                                SELF_FUNCTION, 761, SELF_SESSION,
                                pm.instance_epoch, 2000000ULL, &out);

    payload_manager_tick(&pm, 2000000ULL + SELF_DELAY_USEC, &out);
    payload_manager_tick(&pm, 2000000ULL + SELF_DELAY_USEC + 100000ULL, &out);

    /* A pull long after both the arming and the act: the cause the manager
     * holds is still the Function's own, and A is nowhere in it. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, SELF_FUNCTION, 0,
                          12000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, SELF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_FUNCTION);
    CHECK(st.change_requester_system_id == 0);
    CHECK(st.change_requester_component_id == 0);
    CHECK(st.change_requester_component_id != CLIENT_A_COMPONENT_ID);

    /* And a renewal of that state repeats the same reading rather than
     * reverting to the arming's. */
    payload_manager_tick(&pm, 12500000ULL, &out);
    CHECK(find_payload_state(&out, SELF_FUNCTION, &st));
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_FUNCTION);
    CHECK(st.change_requester_component_id == 0);
}

/* Acceptance: "The Function that demonstrates it is recorded, and it is
 * consistent with ADR-0004, which makes every Mode a Function with its own
 * arming". `proximity` (function id 2) is the Function that demonstrates it,
 * and per ADR-0004 nothing fans out: `command-detonate` is armed and activated
 * in its own right, so an act that only proximity made must leave the other
 * Mode exactly where it was, with no state report of its own on the wire. */
static void test_the_act_moves_no_other_function_on_the_row(void)
{
    struct pm_emit out;
    bomb_setup();

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM,
                                SELF_FUNCTION, 771, SELF_SESSION,
                                pm.instance_epoch, 2000000ULL, &out);

    uint8_t other_reports = state_count_for(&out, 1);
    bool other_moved = state_reports(&out, 1, PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    for (uint64_t t = 2100000ULL; t <= 2000000ULL + SELF_DELAY_USEC + 100000ULL;
         t += 100000ULL) {
        payload_manager_tick(&pm, t, &out);
        other_reports = (uint8_t)(other_reports + state_count_for(&out, 1));
        other_moved |= state_reports(&out, 1, PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    }
    CHECK(other_moved == false);
    CHECK(other_reports == 0); /* it never changed, so it never reported */

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 20000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_UNKNOWN);
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_DISABLED);
}

/* The other half of "whether or not the Client installed a rule": with a
 * PAYLOAD_STATE rule on the Function the tick still puts one copy out — the
 * renewal, which the due rule takes as its own scheduled observation — and when
 * the rule is removed again the renewals carry on, because they ride the
 * reserve rather than the schedule. */
static void test_renewal_survives_a_rule_installed_and_removed(void)
{
    struct pm_emit out;
    bomb_setup();

    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_ARM,
                                SELF_FUNCTION, 781, SELF_SESSION,
                                pm.instance_epoch, 2000000ULL, &out);
    inject_operation_request_as(CLIENT_A_COMPONENT_ID, PAYLOAD_OPERATION_DISARM,
                                SELF_FUNCTION, 782, SELF_SESSION,
                                pm.instance_epoch, 3000000ULL, &out);
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, 400000.0f, SELF_FUNCTION,
                        0, 3100000ULL, &out);

    payload_manager_tick(&pm, 10000000ULL, &out);
    CHECK(state_count_for(&out, SELF_FUNCTION) == 1);

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, -1.0f, SELF_FUNCTION, 0,
                        10100000ULL, &out);
    payload_manager_tick(&pm, 10500000ULL, &out);
    CHECK(state_count_for(&out, SELF_FUNCTION) == 1);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, SELF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

int main(void)
{
    test_armed_function_acts_with_no_request_at_all();
    test_self_activation_field_follows_the_state();
    test_self_activating_state_is_kept_current_with_no_rule();
    test_renewal_survives_a_rule_installed_and_removed();
    test_its_own_act_spends_a_unit_and_reports_the_pool();
    test_the_act_does_not_blame_the_client_that_armed_it();
    test_the_act_moves_no_other_function_on_the_row();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
