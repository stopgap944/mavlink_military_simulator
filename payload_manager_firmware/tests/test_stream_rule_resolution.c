#include "pm_test_helpers.h"

/* Overlapping Stream rules: where several rules match one record, the
 * shortest interval wins and the record has one schedule
 * (Querying and Streaming Reports). The bomb table: payload id 11 with
 * Functions 1 (command-detonate) and 2 (proximity). */

static void pm_setup(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
}

/* The raw-float SET_MESSAGE_INTERVAL, so a case can name payload, Function
 * and record selectors independently, 0 wildcard at each level. */
static void inject_set_interval_selectors(uint32_t message_id, float interval_usec,
                                          float payload_selector,
                                          float function_selector,
                                          float record_selector,
                                          uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  MAV_CMD_SET_MESSAGE_INTERVAL, 0,
                                  (float)message_id, interval_usec,
                                  payload_selector, function_selector,
                                  record_selector, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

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

static uint8_t emit_count_resource_for_function(const struct pm_emit *out,
                                                uint16_t function_id)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_RESOURCE) {
            continue;
        }
        mavlink_payload_resource_t r;
        mavlink_msg_payload_resource_decode(&out->msgs[i], &r);
        if (r.function_id == function_id) {
            n++;
        }
    }
    return n;
}

static mavlink_command_ack_t ack_of(const struct pm_emit *out)
{
    mavlink_command_ack_t ack;
    memset(&ack, 0, sizeof(ack));
    const mavlink_message_t *m = emit_first(out, MAVLINK_MSG_ID_COMMAND_ACK);
    if (m != NULL) {
        mavlink_msg_command_ack_decode(m, &ack);
    }
    return ack;
}

/* A wildcard rule and a single-Function rule over the same Function send that
 * record once, at the shorter interval; the Function only the wildcard names
 * keeps its own stream at the wildcards. */
static void test_wildcard_plus_narrow_rule_emits_one_copy_per_record(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* Only the 250 ms rule is due: one copy of Function 1. */
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);

    /* Both rules are due: Function 1 is one record with one schedule, so one
     * copy — not one per matching rule. Function 2 matches only the
     * wildcard, at 500 ms. */
    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);

    /* The shortest interval keeps the rhythm it was installed with. */
    payload_manager_tick(&pm, 1750000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);

    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);
}

/* A rule installed later with a shorter interval takes over the schedule of
 * the records it matches; the records it does not match keep the schedule
 * they had. */
static void test_shorter_rule_installed_later_takes_over_the_schedule(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);

    /* Halfway to the wildcard's next observation, a 250 ms rule for
     * Function 1 is installed: it takes Function 1's schedule over from
     * here, anchored at its install. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1500000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* Function 1 now reports at the 250 ms interval, not the 500 ms one it
     * would have kept alone. */
    payload_manager_tick(&pm, 1750000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);

    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);
}

/* Removing the shorter rule falls the record back to the next shortest
 * matching interval rather than to silence. */
static void test_removing_the_shorter_rule_falls_back_not_silent(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, -1.0f,
                                  11.0f, 1.0f, 0.0f, 1500000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* The wildcard is between observations at its own 500 ms rhythm, which
     * its shadowed visits kept — Function 1 falls back to that rhythm. */
    payload_manager_tick(&pm, 1750000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 0);

    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);
}

/* Two rules whose selector tuples differ are two rules even when one shadows
 * the other on every record: the shorter schedules, the shadowed one keeps
 * its identity in the table for a later removal by its own exact tuple. */
static void test_shadowed_rule_keeps_its_identity_for_removal(void)
{
    struct pm_emit out;
    pm_setup();

    /* Same message id, same reach, different tuples: payload 0 and payload 11
     * both select this payload, so 500 ms and 250 ms are separate rules and
     * the 250 ms one wins every record. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);

    /* Remove the winner by its exact tuple: accepted, and the stream falls
     * back to the shadowed rule — proof the removal took the winner and not
     * the shadowed rule that never emitted. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, -1.0f,
                                  11.0f, 0.0f, 0.0f, 1300000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);

    /* The shadowed rule now answers to its own exact tuple; removing it
     * silences the stream, proof it was the table entry all along. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, -1.0f,
                                  0.0f, 0.0f, 0.0f, 1500000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1750000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* Every scheduled report under overlapping rules is a fresh observation with
 * its own report_sequence and observation time, so a Client that
 * de-duplicates by sequence still works. */
static void test_overlapping_rule_reports_stay_fresh_observations(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);

    uint32_t previous_sequence = 0;
    uint64_t previous_time = 0;
    const uint64_t ticks[] = {1250000ULL, 1500000ULL, 1750000ULL, 2000000ULL};
    for (size_t t = 0; t < sizeof(ticks) / sizeof(ticks[0]); t++) {
        payload_manager_tick(&pm, ticks[t], &out);
        mavlink_payload_state_t st;
        if (!find_payload_state(&out, 1, &st)) {
            CHECK(false);
            continue;
        }
        /* Fresh time, risen sequence — never the same observation twice. */
        CHECK(st.observation_time_usec == ticks[t]);
        CHECK(st.report_sequence > previous_sequence);
        previous_sequence = st.report_sequence;
        previous_time = st.observation_time_usec;
    }
    CHECK(previous_time == 2000000ULL);
}

/* A renewal colliding with two due rules on one tick still puts one copy on
 * the wire: the renewal wins the slot and both rules take that same copy,
 * their schedules advancing so neither rhythm shifts. */
static void test_renewal_under_two_due_rules_stays_one_copy(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);

    /* Arm Function 1: its half-validity renewal lands every 500 ms from the
     * change, meeting both rules' due ticks. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 441, 5150u, 2000000ULL, &out);

    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);

    payload_manager_tick(&pm, 2750000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);

    payload_manager_tick(&pm, 3000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);
}

/* The pool record resolves the same way: a wildcard rule and a narrow rule
 * over the one pool give each filed copy one schedule at the shortest
 * matching interval. */
static void test_resource_record_resolves_to_one_schedule(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 500000.0f,
                                  11.0f, 0.0f, 1.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 250000.0f,
                                  11.0f, 1.0f, 1.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_resource_for_function(&out, 1) == 1);
    CHECK(emit_count_resource_for_function(&out, 2) == 0);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_resource_for_function(&out, 1) == 1);
    CHECK(emit_count_resource_for_function(&out, 2) == 1);
}

/* ---- § Querying and Streaming Reports: every scheduled
 * PAYLOAD_STATE/RESOURCE/INHIBIT/MEASUREMENT report "is a new observation,
 * with its own report_sequence", and `report_sequence` shows gaps within its
 * scope. So a sequence number must not be consumed by a report that never
 * happened: a shadowed rule (one whose every record is scheduled by a shorter
 * rule) emits nothing and must leave the record's sequence untouched, or a
 * Client de-duplicating by sequence sees a gap with no frame behind it and
 * re-requests a record that is in fact current.
 *
 * Two PAYLOAD_INHIBIT wildcards over the same safe-separation record: 250 ms
 * (wins every record) and 600 ms (shadowed on every record). Installed at the
 * same instant, so the 600 ms rule is due at 600 ms while the 250 ms rule is
 * not: its pass emits nothing, and the sequence must not advance. The next
 * 250 ms observation must then be exactly one above the last one seen — no
 * gap. */
static bool inhibit_seq(const struct pm_emit *out, uint32_t *seq)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&out->msgs[i], &r);
        if (r.inhibit_id == PM_INHIBIT_ID_SAFE_SEPARATION_TIMER) {
            *seq = r.report_sequence;
            return true;
        }
    }
    return false;
}

static bool measurement_seq(const struct pm_emit *out, uint32_t *seq)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) {
            continue;
        }
        mavlink_payload_measurement_t m;
        mavlink_msg_payload_measurement_decode(&out->msgs[i], &m);
        if (m.measurement_id == PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING) {
            *seq = m.report_sequence;
            return true;
        }
    }
    return false;
}

/* Arm + activate the bomb's Function 1 to open the safe separation window,
 * which stays open for the whole (sub-second) walk. */
static void open_safe_separation_walk(uint64_t now_usec, struct pm_emit *out,
                                      uint32_t *seq)
{
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 901, 55, now_usec, out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 902, 55,
                             now_usec + 1000ULL, out);
    /* The OPEN report is the first observation of the record. */
    CHECK(inhibit_seq(out, seq));
}

static void test_shadowed_inhibit_rule_does_not_burn_report_sequence(void)
{
    struct pm_emit out;
    pm_setup();
    uint32_t last = 0;
    open_safe_separation_walk(2000000ULL, &out, &last);

    /* 250 ms (payload 11) wins; 600 ms (payload wildcard) is shadowed. Both
     * installed at 2 002 000, so their schedules anchor there. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 250000.0f,
                                  11.0f, 0.0f, 0.0f, 2002000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 600000.0f,
                                  0.0f, 0.0f, 0.0f, 2002000ULL, &out);

    const uint64_t ticks[] = {
        2252000ULL, /* 250 due: observation, seq+1 */
        2502000ULL, /* 250 due: observation, seq+1 */
        2602000ULL, /* only 600 due: shadowed, emits nothing */
        2752000ULL, /* 250 due: observation must be the next seq, no gap */
    };
    for (size_t t = 0; t < sizeof(ticks) / sizeof(ticks[0]); t++) {
        payload_manager_tick(&pm, ticks[t], &out);
        uint32_t s;
        if (inhibit_seq(&out, &s)) {
            CHECK(s == last + 1); /* consecutive: a shadowed pass burned none */
            last = s;
        }
    }
    /* The walk really produced observations past the OPEN report. */
    CHECK(last >= 3u);
}

/* The same rule for the countdown measurement: its report_sequence rises with
 * every observation, so a shadowed PAYLOAD_MEASUREMENT rule's pass must not
 * consume a sequence number for a report it never sent. */
static void test_shadowed_measurement_rule_does_not_burn_report_sequence(void)
{
    struct pm_emit out;
    pm_setup();
    uint32_t last = 0;
    open_safe_separation_walk(2000000ULL, &out, &last);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 250000.0f,
                                  11.0f, 0.0f, 0.0f, 2002000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 600000.0f,
                                  0.0f, 0.0f, 0.0f, 2002000ULL, &out);

    const uint64_t ticks[] = {2252000ULL, 2502000ULL, 2602000ULL, 2752000ULL};
    bool first_seen = false;
    for (size_t t = 0; t < sizeof(ticks) / sizeof(ticks[0]); t++) {
        payload_manager_tick(&pm, ticks[t], &out);
        uint32_t s;
        if (measurement_seq(&out, &s)) {
            if (!first_seen) {
                last = s; /* anchor at the first scheduled observation */
                first_seen = true;
            } else {
                CHECK(s == last + 1);
                last = s;
            }
        }
    }
    /* The walk really produced scheduled observations. */
    CHECK(first_seen);
    CHECK(last >= 3u);
}

int main(void)
{
    test_wildcard_plus_narrow_rule_emits_one_copy_per_record();
    test_shorter_rule_installed_later_takes_over_the_schedule();
    test_removing_the_shorter_rule_falls_back_not_silent();
    test_shadowed_rule_keeps_its_identity_for_removal();
    test_overlapping_rule_reports_stay_fresh_observations();
    test_renewal_under_two_due_rules_stays_one_copy();
    test_resource_record_resolves_to_one_schedule();
    test_shadowed_inhibit_rule_does_not_burn_report_sequence();
    test_shadowed_measurement_rule_does_not_burn_report_sequence();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
