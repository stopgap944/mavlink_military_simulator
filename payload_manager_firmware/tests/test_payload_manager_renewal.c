/* The renewal duty: an armed Function keeps refreshing its state report, and
 * a Function that has just left that live condition keeps refreshing the new
 * state long enough for a Client briefly out of step to catch it. Every
 * inhibit record raised this Instance takes the same duty, so a Client that
 * lost a record's open report learns it is held rather than reading silence
 * as clear.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * operation requests and ticks in, emitted messages out. Every assertion is
 * on what the core emits, never on internal fields or wire byte counts. The
 * injected clock proves the half-validity cadence and the three-period tail
 * without waiting in real time.
 */
#include "pm_test_helpers.h"
/* The renewal anchor, for the cases that open the duty on a state the seam
 * cannot put a Function into; the module's priv header is where it is
 * declared. */
#include "payload_manager_priv.h"

/* The session this suite's Client has always sent its operations under. */
#define TEST_RENEWAL_SESSION 55

/* The bomb's Functions report valid_for_msec = 1000, so the renewal duty is
 * half that: one state report every 500 ms while live. The tail after leaving
 * a live condition lasts three validity periods: 3000 ms. */
#define VALID_FOR_USEC     1000000ULL
#define RENEWAL_USEC       (VALID_FOR_USEC / 2ULL)
#define TAIL_USEC          (VALID_FOR_USEC * 3ULL)

static struct payload_manager pm;

static void pm_setup(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
}


#define emit_count_heartbeat(out) emit_count((out), MAVLINK_MSG_ID_HEARTBEAT)

/* Count emitted PAYLOAD_STATE reports for one Function. */
static uint8_t emit_count_state_for_function(const struct pm_emit *out,
                                             uint16_t function_id)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(&out->msgs[i], &st);
        if (st.function_id == function_id) {
            n++;
        }
    }
    return n;
}

/* A Function in a live state renews its state report at no more than half
 * the validity period it last reported, on the injected clock. */
static void test_armed_function_renews_at_half_the_validity_period(void)
{
    struct pm_emit out;
    pm_setup();

    /* The arm is the change-driven report: the first observation of the
     * armed state, stamped with the validity period the renewal then halves. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 301, TEST_RENEWAL_SESSION, 2000000ULL, &out);
    mavlink_payload_state_t change;
    CHECK(find_payload_state(&out, 1, &change));
    CHECK(change.valid_for_msec == 1000);

    payload_manager_tick(&pm, 2499999ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);

    payload_manager_tick(&pm, 2000000ULL + RENEWAL_USEC, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    mavlink_payload_state_t renewal;
    CHECK(find_payload_state(&out, 1, &renewal));
    CHECK(renewal.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(renewal.observation_time_usec == 2000000ULL + RENEWAL_USEC);
    CHECK(renewal.report_sequence == change.report_sequence + 1);

    payload_manager_tick(&pm, 2000000ULL + 2 * RENEWAL_USEC - 1, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);

    payload_manager_tick(&pm, 2000000ULL + 2 * RENEWAL_USEC, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
}

/* A Function that leaves the live condition keeps renewing the NEW state for
 * three validity periods, then goes quiet, so a client briefly out of step
 * still catches the change. */
static void test_leaving_live_state_renews_new_state_for_three_periods(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 311, TEST_RENEWAL_SESSION, 2000000ULL, &out);
    /* Disarm: the change report is the first observation of the new state,
     * and the tail runs from here. */
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 1, 312, TEST_RENEWAL_SESSION, 3000000ULL, &out);
    mavlink_payload_state_t change;
    CHECK(find_payload_state(&out, 1, &change));
    CHECK(change.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);

    /* The whole tail window keeps refreshing the disarmed state, at the same
     * half-validity cadence, last report landing at three validity periods
     * after the change. */
    bool renews_across_tail = true;
    for (uint64_t t = 3000000ULL + RENEWAL_USEC; t <= 3000000ULL + TAIL_USEC;
         t += RENEWAL_USEC) {
        payload_manager_tick(&pm, t, &out);
        mavlink_payload_state_t st;
        if (emit_count_state_for_function(&out, 1) != 1 ||
            !find_payload_state(&out, 1, &st) ||
            st.activation_state != PAYLOAD_ACTIVATION_STATE_DISARMED) {
            renews_across_tail = false;
        }
    }
    CHECK(renews_across_tail);

    /* Past the tail it is quiet: no renewal, until a request or rule asks. */
    payload_manager_tick(&pm, 3000000ULL + TAIL_USEC + RENEWAL_USEC, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);
    payload_manager_tick(&pm, 3000000ULL + TAIL_USEC + 2 * RENEWAL_USEC, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);
}

/* Re-entering a live state inside the tail renews on without a deadline. */
static void test_rearming_during_the_tail_keeps_renewing(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 321, TEST_RENEWAL_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 1, 322, TEST_RENEWAL_SESSION, 3000000ULL, &out);
    /* Live again well inside the three-period window. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 323, TEST_RENEWAL_SESSION, 4000000ULL, &out);

    /* Past where the tail would have ended: still refreshing, now armed. */
    payload_manager_tick(&pm, 3000000ULL + TAIL_USEC + RENEWAL_USEC, &out);
    mavlink_payload_state_t st;
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* A Function that was never live has no renewal duty at all: the unsolicited
 * intervals default to zero, so startup, change, renewal and the Events
 * interface's own protocol frames (heartbeat and the periodic
 * CURRENT_EVENT_SEQUENCE of issue #33) are the only unsolicited traffic, and
 * a disarmed boot stays quiet. */
static void test_disarmed_at_boot_stays_quiet(void)
{
    struct pm_emit out;
    pm_setup();

    bool quiet = true;
    for (uint64_t t = 1000000ULL; t <= 6000000ULL; t += RENEWAL_USEC) {
        payload_manager_tick(&pm, t, &out);
        if (emit_count_state_for_function(&out, 1) != 0 ||
            emit_count_state_for_function(&out, 2) != 0 ||
            out.count != emit_count_heartbeat(&out) +
                              emit_count(&out,
                                  MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE)) {
            quiet = false;
        }
    }
    CHECK(quiet);
}

/* MAV_CMD_SET_MESSAGE_INTERVAL for PAYLOAD_STATE, addressed by the
 * payload_id/function_id selectors ticket 03 fixed. */
static void inject_set_interval_state(uint16_t function_selector,
                                      float interval_usec, uint64_t now_usec,
                                      struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  MAV_CMD_SET_MESSAGE_INTERVAL, 0,
                                  (float)MAVLINK_MSG_ID_PAYLOAD_STATE,
                                  interval_usec,
                                  (float)pm_config_bomb.payload_id,
                                  (float)function_selector, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* The one interaction: a tick where a renewal and a scheduled rule report are
 * both due sends ONE copy of the state report, not two identical ones. The
 * renewal takes precedence and the due rule takes that same copy as its
 * scheduled observation, so the rule's own rhythm carries on. */
static void test_renewal_and_scheduled_report_collide_into_one_copy(void)
{
    struct pm_emit out;
    pm_setup();

    /* A 500 ms rule that meets the half-validity renewal exactly. */
    inject_set_interval_state(1, 500000.0f, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 331, TEST_RENEWAL_SESSION, 2000000ULL, &out);

    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    payload_manager_tick(&pm, 3000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);

    /* Disarm: the tail renewals now collide with the rule too. */
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 1, 332, TEST_RENEWAL_SESSION, 3750000ULL, &out);
    payload_manager_tick(&pm, 4250000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    payload_manager_tick(&pm, 4750000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    payload_manager_tick(&pm, 6750000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);

    /* The tail is over, but the installed rule survives the collisions and
     * keeps streaming one fresh copy an interval after the last one. */
    payload_manager_tick(&pm, 7250000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    payload_manager_tick(&pm, 7500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);
    payload_manager_tick(&pm, 7750000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
}

/* Renewals come from the safety reserve: a Function renews with no rule
 * naming it, and keeps renewing when the only installed rules are removed. */
static void test_renewal_is_independent_of_the_stream_rule_table(void)
{
    struct pm_emit out;
    pm_setup();

    /* A rule only for Function 2 — the armed Function 1 has none. */
    inject_set_interval_state(2, 400000.0f, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 341, TEST_RENEWAL_SESSION, 2000000ULL, &out);

    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);

    /* Take the rule away: the renewal duty is untouched. */
    inject_set_interval_state(2, -1.0f, 2600000ULL, &out);
    payload_manager_tick(&pm, 3000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);
}

/* A renewal is the same report a change would drive, not a reduced form:
 * every field matches the change report except the new observation time and
 * the risen sequence. */
static void test_renewal_carries_full_change_report_content(void)
{
    struct pm_emit out;
    pm_setup();

    /* Proximity: self-activating, so its report carries a real value in the
     * field a reduced form would be tempted to drop. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 351, TEST_RENEWAL_SESSION, 2000000ULL, &out);
    mavlink_payload_state_t change;
    CHECK(find_payload_state(&out, 2, &change));

    payload_manager_tick(&pm, 2500000ULL, &out);
    mavlink_payload_state_t renewal;
    CHECK(find_payload_state(&out, 2, &renewal));

    CHECK(renewal.instance_epoch == change.instance_epoch);
    CHECK(renewal.valid_for_msec == change.valid_for_msec);
    CHECK(renewal.time_uncertainty_usec == change.time_uncertainty_usec);
    CHECK(renewal.payload_id == change.payload_id);
    CHECK(renewal.function_id == change.function_id);
    CHECK(renewal.original_system_id == change.original_system_id);
    CHECK(renewal.original_component_id == change.original_component_id);
    CHECK(renewal.time_basis == change.time_basis);
    CHECK(renewal.availability == change.availability);
    CHECK(renewal.activation_state == change.activation_state);
    CHECK(renewal.health == change.health);
    CHECK(renewal.data_quality == change.data_quality);
    CHECK(renewal.self_activation == PAYLOAD_SELF_ACTIVATION_ENABLED);
    /* The two fields a fresh observation must differ on. */
    CHECK(renewal.observation_time_usec == 2500000ULL);
    CHECK(renewal.report_sequence == change.report_sequence + 1);
}

/* The per-type default interval field is retained in the configuration: a
 * rule restored to 0 streams at the table's rate, so a default stream stays
 * a data change rather than new logic. */
static void test_default_interval_field_streams_as_a_data_change(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    cfg.default_interval_usec[PM_STREAM_STATE] = 300000u;
    payload_manager_init(&pm, &cfg);

    /* Interval 0 restores the configured default for that report. */
    inject_set_interval_state(1, 0.0f, 1000000ULL, &out);

    /* Function 1 is disarmed and was never live, so this traffic is the
     * data-driven default stream, not the renewal duty. */
    payload_manager_tick(&pm, 1299999ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);
    payload_manager_tick(&pm, 1300000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    payload_manager_tick(&pm, 1599999ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);
    payload_manager_tick(&pm, 1600000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
}

/* ---- The inhibit half of the duty ----
 *
 * The law renews every listed PAYLOAD_INHIBIT in the same way as a Function's
 * state, from the same reserve and independent of any rule, "so suspending,
 * removing, or losing a rule never stops them". The records this manager
 * names itself are the listed inventory with the catalogue absent (ADR-0005),
 * so a record raised without a rule installed renews for as long as it holds
 * rather than leaving a Client to read silence as clear.
 */

/* The record copies a fresh observation puts on the wire: one per Function
 * advertising the inhibit capability, all sharing one report_sequence. */
static uint8_t emit_count_inhibit(const struct pm_emit *out, uint16_t inhibit_id)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&out->msgs[i], &r);
        if (r.inhibit_id == inhibit_id) {
            n++;
        }
    }
    return n;
}

static bool find_inhibit(const struct pm_emit *out, uint16_t inhibit_id,
                         mavlink_payload_inhibit_t *rec)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&out->msgs[i], &r);
        if (r.inhibit_id == inhibit_id) {
            *rec = r;
            return true;
        }
    }
    return false;
}

/* A held link-loss record renews at half its validity period with no rule
 * installed, and after it clears the CLEAR renews for the same three-period
 * tail before the record goes quiet. */
static void test_held_inhibit_renews_then_clears_through_the_tail(void)
{
    struct pm_emit out;
    pm_setup();

    payload_manager_report_link(&pm, true, 2000000ULL, &out);
    mavlink_payload_inhibit_t change;
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS, &change));
    CHECK(change.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    payload_manager_tick(&pm, 2499999ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 0);

    payload_manager_tick(&pm, 2500000ULL, &out);
    mavlink_payload_inhibit_t renewal;
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 2);
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS, &renewal));
    CHECK(renewal.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
    CHECK(renewal.valid_for_msec == change.valid_for_msec);
    CHECK(renewal.observation_time_usec == 2500000ULL);
    /* A renewal is a fresh observation of the held record, not a repeat of
     * the open report: the sequence rises as a scheduled copy's would. */
    CHECK(renewal.report_sequence == change.report_sequence + 1);

    payload_manager_tick(&pm, 3000000ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 2);

    /* The link returns: the close is the change that opens the tail, whose
     * last renewal lands at exactly three validity periods after it. */
    payload_manager_report_link(&pm, false, 3200000ULL, &out);
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS, &change));
    CHECK(change.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);

    payload_manager_tick(&pm, 3200000ULL + TAIL_USEC, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 2);
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS, &renewal));
    CHECK(renewal.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);

    payload_manager_tick(&pm, 3200000ULL + TAIL_USEC + RENEWAL_USEC, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 0);
}

/* The case the silence hid: a Safe separation window held for its whole
 * configured duration, no rule installed, and one report each half period
 * until the window closes. */
static void test_held_window_renews_with_no_rule_installed(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    cfg.safe_separation_duration_usec = 2000000u;
    payload_manager_init(&pm, &cfg);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 361, TEST_RENEWAL_SESSION, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 362, TEST_RENEWAL_SESSION, 1100000ULL, &out);
    mavlink_payload_inhibit_t opened;
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, &opened));
    CHECK(opened.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    /* Half periods from the open through the end instant, where the countdown
     * reads zero and the record still holds. */
    bool renews_across_window = true;
    for (uint64_t t = 1600000ULL; t <= 3100000ULL; t += RENEWAL_USEC) {
        payload_manager_tick(&pm, t, &out);
        mavlink_payload_inhibit_t rec;
        if (emit_count_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER) != 2 ||
            !find_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, &rec) ||
            rec.inhibit_state != PAYLOAD_INHIBIT_STATE_ACTIVE) {
            renews_across_window = false;
        }
    }
    CHECK(renews_across_window);

    /* The close is a change, one tick past the end instant; its CLEAR then
     * renews through the tail and stops. */
    payload_manager_tick(&pm, 3100001ULL, &out);
    mavlink_payload_inhibit_t closed;
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, &closed));
    CHECK(closed.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);
    payload_manager_tick(&pm, 3100001ULL + RENEWAL_USEC, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER) == 2);
    payload_manager_tick(&pm, 3100001ULL + TAIL_USEC + RENEWAL_USEC, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER) == 0);
}

/* A record's renewal is the same report a change would drive, not a reduced
 * form. The Safe separation record is the one with a field a reduced form
 * would be tempted to drop: the countdown it links while the window holds. */
static void test_inhibit_renewal_carries_full_change_report_content(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    cfg.safe_separation_duration_usec = 2000000u;
    payload_manager_init(&pm, &cfg);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 371, TEST_RENEWAL_SESSION, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 372, TEST_RENEWAL_SESSION, 1100000ULL, &out);
    mavlink_payload_inhibit_t change;
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, &change));
    CHECK(change.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    payload_manager_tick(&pm, 1600000ULL, &out);
    mavlink_payload_inhibit_t renewal;
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, &renewal));

    CHECK(renewal.instance_epoch == change.instance_epoch);
    CHECK(renewal.valid_for_msec == change.valid_for_msec);
    CHECK(renewal.time_uncertainty_usec == change.time_uncertainty_usec);
    CHECK(renewal.payload_id == change.payload_id);
    CHECK(renewal.function_id == change.function_id);
    CHECK(renewal.original_system_id == change.original_system_id);
    CHECK(renewal.original_component_id == change.original_component_id);
    CHECK(renewal.time_basis == change.time_basis);
    CHECK(renewal.inhibit_id == change.inhibit_id);
    CHECK(renewal.inhibit_state == change.inhibit_state);
    CHECK(renewal.inhibit_reason == change.inhibit_reason);
    CHECK(renewal.reason_source_component_id == change.reason_source_component_id);
    /* A renewal that dropped the countdown would still say ACTIVE and leave
     * the Client with nothing to show for the window it is waiting out. */
    CHECK(renewal.measurement_id == change.measurement_id);
    CHECK(renewal.measurement_role == change.measurement_role);
    /* The two fields a fresh observation must differ on. */
    CHECK(renewal.observation_time_usec == 1600000ULL);
    CHECK(renewal.report_sequence == change.report_sequence + 1);
}

/* A PAYLOAD_INHIBIT rule due on the same tick as the renewal takes the
 * renewal's copy as its scheduled observation, as PAYLOAD_STATE does: one
 * report on the wire, and the rule's own rhythm carries on. */
static void test_inhibit_renewal_and_scheduled_rule_collide_into_one_copy(void)
{
    struct pm_emit out;
    pm_setup();

    /* A wildcard rule on the inhibit records whose rhythm meets the renewal's
     * exactly at 3000000. */
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 400000.0f, 0, 0,
                        1000000ULL, &out);
    payload_manager_report_link(&pm, true, 2000000ULL, &out);

    /* The rule alone: the renewal is not due yet. */
    payload_manager_tick(&pm, 2200000ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 2);

    /* Both due: two copies, not four. */
    payload_manager_tick(&pm, 3000000ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 2);

    /* The rule on its own again, one interval after the collision. */
    payload_manager_tick(&pm, 3400000ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 2);
}

/* A change-driven close landing on the tick a PAYLOAD_INHIBIT rule is due is
 * answered the same way as the renewal's collision: the rule takes the
 * change's copy as its scheduled observation, one report on the wire (the
 * window closing on a due tick put two pairs there before, issue #45). */
static void test_inhibit_close_and_scheduled_rule_collide_into_one_copy(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    cfg.safe_separation_duration_usec = 2000000u;
    payload_manager_init(&pm, &cfg);

    /* A wildcard rule whose rhythm meets the window's close exactly: the
     * window opens at the 1100000 Activation and ends at 3100000, and the
     * rule, installed at 1000000 on a 700 ms cadence, is due again at the
     * 3100001 tick that closes it. */
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 700000.0f, 0, 0,
                        1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 381, TEST_RENEWAL_SESSION, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 382, TEST_RENEWAL_SESSION, 1100000ULL, &out);

    /* The tick before the collision: a renewal answers the rule, one copy. */
    payload_manager_tick(&pm, 2400000ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER) == 2);
    mavlink_payload_inhibit_t before;
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, &before));

    /* Close and due rule on one tick: two frames, not four, and the one
     * fresh observation reads CLEAR with the next sequence number. */
    payload_manager_tick(&pm, 3100001ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER) == 2);
    mavlink_payload_inhibit_t closed;
    CHECK(find_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, &closed));
    CHECK(closed.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);
    CHECK(closed.report_sequence == before.report_sequence + 1);

    /* The rule's rhythm carries on: the next due tick meets a tail renewal
     * and still puts one copy out. */
    payload_manager_tick(&pm, 3800001ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER) == 2);
}

/* ---- A row that leaves valid_for_msec at 0 (issue #44) ----
 *
 * The report field must not be 0, so both halves of the duty read the row
 * through one accessor floored at the smallest value the field allows, 1 ms:
 * the zero row's reports are stamped 1 and stay showable as current, its
 * renewal guard is live at half the floor instead of firing on every tick,
 * and the record half takes the same floored datum as the shortest window
 * it is filed under, so the two halves of one duty agree about one row. */

/* The zero row's own state reports carry the floor, and its renewal waits
 * half the floored period rather than re-emitting every tick. */
static void test_zero_validity_row_reports_the_floor_and_renews_at_it(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    cfg.functions[1].valid_for_msec = 0;
    payload_manager_init(&pm, &cfg);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 381, TEST_RENEWAL_SESSION, 2000000ULL, &out);
    mavlink_payload_state_t change;
    CHECK(find_payload_state(&out, 2, &change));
    CHECK(change.valid_for_msec == 1);

    /* A tick 100 us after the change is not yet due: the guard is live, so
     * the row does not re-emit PAYLOAD_STATE every tick. */
    payload_manager_tick(&pm, 2000100ULL, &out);
    CHECK(emit_count_state_for_function(&out, 2) == 0);

    /* Half the floored period is due, and the renewal carries the floor. */
    payload_manager_tick(&pm, 2000500ULL, &out);
    CHECK(emit_count_state_for_function(&out, 2) == 1);
    mavlink_payload_state_t renewal;
    CHECK(find_payload_state(&out, 2, &renewal));
    CHECK(renewal.valid_for_msec == 1);
}

/* The record half reads the same floor: the copy filed under the zero row
 * is stamped 1, not 0, and the record renews at half the floor — the zero
 * row's own cadence — not at the other row's 500 ms window, which had the
 * two halves of one duty disagreeing about one field. */
static void test_zero_validity_row_sets_the_record_cadence_to_the_floor(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    cfg.functions[1].valid_for_msec = 0;
    payload_manager_init(&pm, &cfg);

    payload_manager_report_link(&pm, true, 2000000ULL, &out);
    bool zero_row_copy_stamped = false;
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&out.msgs[i], &r);
        if (r.inhibit_id == PM_INHIBIT_ID_LINK_LOSS && r.function_id == 2) {
            zero_row_copy_stamped = r.valid_for_msec == 1;
        }
    }
    CHECK(zero_row_copy_stamped);

    /* Not due at 100 us past the change, due at half the floor: both halves
     * of the duty run on the same 500 us. */
    payload_manager_tick(&pm, 2000100ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 0);
    payload_manager_tick(&pm, 2000500ULL, &out);
    CHECK(emit_count_inhibit(&out, PM_INHIBIT_ID_LINK_LOSS) == 2);
}

/* ---- The PROTECTIVE branch and the UNKNOWN clause (issue #130) ----
 *
 * § Report Renewal and Display keeps the duty open beyond the tail for two
 * readings no shipped row exercises: a Function advertising PROTECTIVE is on
 * duty through its resting states, "whether or not the vehicle is airborne",
 * and UNKNOWN is a live state for a Function that can report ARMED or ACTIVE.
 * No shipped row advertises PROTECTIVE (ADR-0007) and the core never emits
 * UNKNOWN (ICD §15), so these cases seed the flag on their own copy of the
 * bomb row and place an UNKNOWN state directly, as the heartbeat ladder case
 * in the per-function arming suite places its unreachable states. INACTIVE is
 * left untested: no shipped row reports it (ICD §15), and the branch reads it
 * exactly as DISARMED. */

/* A PROTECTIVE row stays current through DISARMED, COMPLETED and UNKNOWN: the
 * three-period tail that quiets an ordinary row does not end its duty. */
static void test_protective_row_renews_past_the_tail(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    cfg.functions[0].capability_flags |= PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE;
    payload_manager_init(&pm, &cfg);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 391, TEST_RENEWAL_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 1, 392, TEST_RENEWAL_SESSION, 3000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);

    /* Well past the tail (which ended at 6000000): the disarmed protection
     * is still reporting, and a stale one would hide whether it holds. */
    payload_manager_tick(&pm, 10000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);

    /* The COMPLETED leg: arm and activate, spending the row's one Unit, and
     * the duty stays open past where the tail would have ended. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 393, TEST_RENEWAL_SESSION, 11000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 394, TEST_RENEWAL_SESSION, 11200000ULL, &out);
    payload_manager_tick(&pm, 11300000ULL, &out);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);

    payload_manager_tick(&pm, 16500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);

    /* UNKNOWN is a state a protection may be relied on in too: place the
     * row there, anchor the duty as a change would, and it stays open. */
    pm.functions[0].activation_state = PAYLOAD_ACTIVATION_STATE_UNKNOWN;
    pm_renewal_on_change(&pm, 0, 17000000ULL);
    payload_manager_tick(&pm, 21000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_UNKNOWN);
}

/* What keeps the duty open through UNKNOWN: the first bullet's clause — a
 * Function that can report ARMED or ACTIVE, which is what its DISARM and
 * DEACTIVATE flags declare (PAYLOAD_CAPABILITY_FLAGS) — and PROTECTIVE on its
 * own, the recovery-chute row that protects without ever reporting ARMED.
 * The tail still ends it for a Function that can neither report nor protect. */
static void test_unknown_keeps_the_duty_only_for_reporting_or_protective_rows(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    /* Function 1 advertises DISARM and DEACTIVATE on the shipped row; strip
     * both from Function 2, with the self-activation that would keep its duty
     * open by another clause. */
    cfg.functions[1].capability_flags &=
        ~(PAYLOAD_CAPABILITY_FLAGS_DISARM |
          PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE |
          PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING);
    payload_manager_init(&pm, &cfg);

    /* The core never emits UNKNOWN (ICD §15), so the states are placed and
     * the duty anchored as a state change anchors it. */
    pm.functions[0].activation_state = PAYLOAD_ACTIVATION_STATE_UNKNOWN;
    pm.functions[1].activation_state = PAYLOAD_ACTIVATION_STATE_UNKNOWN;
    pm_renewal_on_change(&pm, 0, 2000000ULL);
    pm_renewal_on_change(&pm, 1, 2000000ULL);

    /* Well past where the tail ran out (5000000): the row that could report
     * ARMED or ACTIVE is still renewing its unknown state; the other is
     * quiet. */
    payload_manager_tick(&pm, 6500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);

    /* The PROTECTIVE leg on its own: give that quiet row the flag without
     * returning DISARM or DEACTIVATE — the chute that protects but cannot
     * report ARMED — and UNKNOWN keeps renewing on the second bullet alone,
     * not on the first clause hiding inside it. */
    cfg.functions[1].capability_flags |= PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE;
    payload_manager_init(&pm, &cfg);
    pm.functions[1].activation_state = PAYLOAD_ACTIVATION_STATE_UNKNOWN;
    pm_renewal_on_change(&pm, 1, 2000000ULL);

    payload_manager_tick(&pm, 6500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 2) == 1);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_UNKNOWN);
}

int main(void)
{
    test_armed_function_renews_at_half_the_validity_period();
    test_leaving_live_state_renews_new_state_for_three_periods();
    test_rearming_during_the_tail_keeps_renewing();
    test_disarmed_at_boot_stays_quiet();
    test_renewal_and_scheduled_report_collide_into_one_copy();
    test_renewal_is_independent_of_the_stream_rule_table();
    test_renewal_carries_full_change_report_content();
    test_default_interval_field_streams_as_a_data_change();
    test_held_inhibit_renews_then_clears_through_the_tail();
    test_held_window_renews_with_no_rule_installed();
    test_inhibit_renewal_carries_full_change_report_content();
    test_inhibit_renewal_and_scheduled_rule_collide_into_one_copy();
    test_inhibit_close_and_scheduled_rule_collide_into_one_copy();
    test_zero_validity_row_reports_the_floor_and_renews_at_it();
    test_zero_validity_row_sets_the_record_cadence_to_the_floor();
    test_protective_row_renews_past_the_tail();
    test_unknown_keeps_the_duty_only_for_reporting_or_protective_rows();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
