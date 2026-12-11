#include "pm_test_helpers.h"

/* Output-path capacity: an over-subscribed Bench link is refused, not
 * silently trimmed (Querying and Streaming Reports). Before a positive
 * interval is accepted the manager computes the worst-case load of the
 * whole schedule — complete frames at the maximum inventory for wildcards —
 * and over budget "answers MAV_RESULT_TEMPORARILY_REJECTED and leaves
 * existing rules unchanged". Nothing is evicted: the Client that is refused
 * still has every rule it installed earlier.
 *
 * The bomb table: payload id 11 with Functions 1 (command-detonate) and 2
 * (proximity). Each suite-local setup copies the row and sets the link's
 * numbers small, so the refusal and the suspension paths are reachable:
 * the budget is a configured number, not an infinite one. */

static struct pm_config cfg;

static void pm_setup_capacity(uint32_t budget_fps, uint16_t inventory)
{
    cfg = pm_config_bomb;
    cfg.bench_link_periodic_budget_fps = budget_fps;
    cfg.bench_link_max_wildcard_inventory = inventory;
    cfg.bench_link_reply_window_usec = 2000000;
    payload_manager_init(&pm, &cfg);
}

/* MAV_CMD_SET_MESSAGE_INTERVAL with the raw selector floats: 0 is the
 * wildcard at each level, so a case can name a narrow rule and a broad one
 * independently. */
static void inject_set_interval_selectors(uint32_t message_id, float interval_usec,
                                          float payload_selector,
                                          float function_selector,
                                          float record_selector,
                                          uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  cfg.system_id, cfg.component_id,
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

/* Over budget the answer is MAV_RESULT_TEMPORARILY_REJECTED, nothing else
 * is sent for the command, and every existing rule is left exactly as it
 * was. The silence-breaker: the refused Client's earlier rule keeps
 * streaming at the rate it was installed with. */
static void test_over_budget_interval_is_temporarily_rejected_and_rules_unchanged(void)
{
    /* 4 frame/s of periodic budget; 250 ms over one record is exactly 4. */
    struct pm_emit out;
    pm_setup_capacity(4, 8);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* Function 2 at the same rate doubles the load: over budget. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_TEMPORARILY_REJECTED);

    /* The refusal evicted nothing and changed nothing: the first rule keeps
     * its own rhythm on the ticks after the refusal. */
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);
    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);
}

/* A wildcard is charged at the maximum inventory, the worst case a wildcard
 * may select — not the count of Functions that happen to exist right now.
 * Two concrete rules for the two live Functions fit the same budget the
 * wildcard alone breaks, even though the wildcard would today emit no more
 * frames than the pair does. */
static void test_wildcard_is_charged_at_max_inventory_not_current_count(void)
{
    struct pm_emit out;
    /* 8 frame/s of budget, inventory 8, the bomb's 250 ms wildcard wildcard
     * charges 8 records x 4 frame/s = 32 > 8; the two concrete rules charge
     * 1 record each = 8 <= 8. */
    pm_setup_capacity(8, 8);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_TEMPORARILY_REJECTED);

    /* The same schedule as two rules naming the two Functions that exist:
     * the worst case is the inventory, and here it is the same number. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* With the inventory at 2 the wildcard's worst case is what exists
     * today, and the same command fits the same budget. */
    pm_setup_capacity(8, 2);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
}

/* Ticket 11 resolved scheduling per record at the shortest matching
 * interval, so the worst-case computation charges each record once at its
 * resolved interval: a rule fully shadowed by a shorter one matching the
 * same records adds no load and must not be the thing that trips the
 * budget. A rule that adds a record does. */
static void test_shadowed_rule_is_not_the_thing_that_trips_the_budget(void)
{
    struct pm_emit out;
    pm_setup_capacity(4, 4);

    /* The schedule at exactly the budget: Function 1 at 250 ms. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* Fully shadowed: a different tuple over the same record at a longer
     * interval — the payload wildcard selects this payload, and Function 1
     * keeps resolving to 250 ms. It adds no load, so it is accepted at a
     * budget the schedule already fills. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  0.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* One copy per 250 ms for Function 1 — the shadowed rule sends no
     * second copy and the record has one schedule. */
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);

    /* The budget is real: a rule that ADDS a record at the resolved rate
     * does trip it. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 2.0f, 0.0f, 1300000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_TEMPORARILY_REJECTED);
}

/* Mutation check for the shaped assertions above: the same command at the
 * same rate is refused at one configured budget and accepted at another.
 * The number in the row decides which intervals are accepted. */
static void test_changing_the_configured_budget_changes_which_intervals_are_accepted(void)
{
    struct pm_emit out;

    pm_setup_capacity(4, 8);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_TEMPORARILY_REJECTED);

    /* The only change is the row's budget: 4 frame/s to 8. The refused
     * interval is now accepted and both streams run. */
    cfg.bench_link_periodic_budget_fps = 8;
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 2.0f, 0.0f, 1250000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);
}

static uint8_t first_statustext_severity(const struct pm_emit *out)
{
    const mavlink_message_t *m = emit_first(out, MAVLINK_MSG_ID_STATUSTEXT);
    if (m == NULL) {
        return 255;
    }
    mavlink_statustext_t st;
    mavlink_msg_statustext_decode(m, &st);
    return st.severity;
}

/* "If the link's capacity falls, the Payload Manager keeps its reserve and
 * suspends whole rules until the schedule fits, broader wildcards before
 * narrower rules" (Querying and Streaming Reports). Suspension is a whole
 * rule: Function 1 keeps streaming from its own narrow rule while the
 * wildcard that also carried Function 2 goes under. */
static void test_capacity_drop_suspends_broadest_rule_first(void)
{
    struct pm_emit out;
    pm_setup_capacity(20, 4);

    /* A: Function 1 alone. B: the INFO wildcard. C: the STATE wildcard on
     * the broadest tuple. All at 500 ms. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_INFO, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);

    /* Capacity falls: only Function 1's own rule fits. */
    cfg.bench_link_periodic_budget_fps = 6;
    payload_manager_tick(&pm, 2000000ULL, &out);
    /* The broadest rule went first — the STATE wildcard took Function 2's
     * record with it — and then the INFO wildcard; the narrow rule on
     * Function 1 is the last thing standing. */
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count_state_for_function(&out, 2) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    /* A STATUSTEXT says so; the second suspension in the same tick is
     * rate-limited away. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) == 1);
    CHECK(first_statustext_severity(&out) == MAV_SEVERITY_WARNING);
}

/* "... and the most recently installed first among equals": two rules of
 * equal breadth, the younger one suspends and the older keeps its stream. */
static void test_most_recently_installed_suspends_first_among_equals(void)
{
    struct pm_emit out;
    pm_setup_capacity(20, 4);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_INFO, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 500000.0f,
                                  11.0f, 0.0f, 1.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 2);

    /* Equal breadth, one must go: the RESOURCE rule was installed last. */
    cfg.bench_link_periodic_budget_fps = 10;
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
}

/* "A suspended rule resumes only when its whole reservation fits, and the
 * Payload Manager sends a rate-limited STATUSTEXT when a rule is suspended
 * or resumed." Half a restored budget does not bring it back; the whole
 * reservation does, with a text and the whole stream. */
static void test_resume_needs_the_whole_reservation_and_emits_status_text(void)
{
    struct pm_emit out;
    pm_setup_capacity(20, 4);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_INFO, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 500000.0f,
                                  11.0f, 0.0f, 1.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    cfg.bench_link_periodic_budget_fps = 10;
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) == 1);
    CHECK(first_statustext_severity(&out) == MAV_SEVERITY_WARNING);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    /* Capacity half-returns: the rule's whole reservation still does not
     * fit, so it stays suspended and no text is spent. */
    cfg.bench_link_periodic_budget_fps = 13;
    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) == 0);

    /* Capacity returns fully: the whole rule resumes, and a resumed-rule
     * STATUSTEXT goes out. */
    cfg.bench_link_periodic_budget_fps = 16;
    payload_manager_tick(&pm, 3600000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) == 1);
    CHECK(first_statustext_severity(&out) == MAV_SEVERITY_INFO);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 2);
}

/* "rate-limited ... so a flapping rule cannot flood the link that is
 * already short of capacity": three further capacity events after the
 * first, and only the one past the rate limit is spoken. */
static void test_capacity_status_text_is_rate_limited(void)
{
    struct pm_emit out;
    pm_setup_capacity(20, 4);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_INFO, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    cfg.bench_link_periodic_budget_fps = 7;
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) == 1); /* suspended */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);

    cfg.bench_link_periodic_budget_fps = 20;
    payload_manager_tick(&pm, 2100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) == 0); /* resumed, quiet */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);

    cfg.bench_link_periodic_budget_fps = 7;
    payload_manager_tick(&pm, 2300000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) == 0); /* suspended, quiet */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);

    cfg.bench_link_periodic_budget_fps = 20;
    payload_manager_tick(&pm, 3200000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) == 1); /* past the limit */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
}

/* "Renewals come from the reserve that each output path keeps for
 * safety-relevant traffic, not from a stream rule, so suspending, removing,
 * or losing a rule never stops them": every installed rule is suspended,
 * yet the armed Function's state renewal keeps its half-validity cadence. */
static void test_renewals_continue_while_a_rule_is_suspended(void)
{
    struct pm_emit out;
    pm_setup_capacity(20, 4);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_INFO, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* Arm Function 1: the renewal duty starts, half its 1 s validity. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 77, 9001,
                             2000000ULL, &out);

    /* Capacity falls to nothing: every rule suspends. */
    cfg.bench_link_periodic_budget_fps = 1;
    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_STATUSTEXT) >= 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);

    /* The renewals keep coming on their 500 ms cadence with no live rule. */
    payload_manager_tick(&pm, 3000000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    payload_manager_tick(&pm, 3500000ULL, &out);
    CHECK(emit_count_state_for_function(&out, 1) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
}

/* "One-shot replies to MAV_CMD_REQUEST_MESSAGE use only the budget that the
 * schedule leaves spare, never the reserve": a schedule that fills the
 * budget leaves no spare, so the query is refused with nothing sent even
 * though the reserve is untouched and ample. */
static void test_one_shot_pull_is_answered_from_spare_budget_not_the_reserve(void)
{
    struct pm_emit out;
    pm_setup_capacity(8, 8);

    /* The schedule fills the 8 frame/s budget exactly. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* No spare for the replies: TEMPORARILY_REJECTED and nothing else. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 0, 0, 1100000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_TEMPORARILY_REJECTED);

    /* Free half the schedule: the same query is answered with its replies. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, -1.0f,
                                  11.0f, 2.0f, 0.0f, 1150000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 0, 0, 1200000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
}

/* Issue #37, resolved against the shipped rows rather than a re-tuned
 * bomb: the dropper row carries a 6 frame/s periodic budget (ICD §3 —
 * 200 fps is the bomb and firearm rows) so the runtime suspension stays
 * reachable on the bench, and a wildcard is charged the row's inventory
 * of 4 records per record type. A wildcard PAYLOAD_STATE rule is
 * therefore charged 4 x its rate — 200, 100 and 40 frame/s at 50, 25 and
 * 10 Hz — against those 6, so every fast rung of the Bench Client's
 * state ladder is refused by the budget before any rule is installed.
 * The refusal is not a Function selector the State report demands (the
 * wildcard is a valid shape at every level, §6) and it is a bare
 * COMMAND_ACK — rule commands answer on the ack; only operation requests
 * answer with PAYLOAD_OPERATION_STATUS. */
static void test_dropper_row_wildcard_state_rule_is_budgeted_per_row(void)
{
    struct pm_emit out;

    cfg = pm_config_dropper;
    payload_manager_init(&pm, &cfg);

    /* The refused rungs, exactly as the live bench saw them. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 20000.0f,
                                  0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(out.count == 1); /* the ack is the whole answer, no status rides it */
    CHECK(ack_of(&out).result == MAV_RESULT_TEMPORARILY_REJECTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 40000.0f,
                                  0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_TEMPORARILY_REJECTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 100000.0f,
                                  0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_TEMPORARILY_REJECTED);

    /* The ladder's 1 Hz rung fits the same budget — 4 records x 1 frame/s
     * = 4 <= 6 — and installs across every Function: three copies one
     * interval after the install. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 1000000.0f,
                                  0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 3);

    /* The 200 frame/s the live report read as "plenty of room" is the
     * bomb row's own budget: the same 50 Hz wildcard fits it to the
     * frame — 4 records x 50 = 200. */
    cfg = pm_config_bomb;
    payload_manager_init(&pm, &cfg);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 20000.0f,
                                  0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
}

int main(void)
{
    test_over_budget_interval_is_temporarily_rejected_and_rules_unchanged();
    test_wildcard_is_charged_at_max_inventory_not_current_count();
    test_shadowed_rule_is_not_the_thing_that_trips_the_budget();
    test_changing_the_configured_budget_changes_which_intervals_are_accepted();
    test_capacity_drop_suspends_broadest_rule_first();
    test_most_recently_installed_suspends_first_among_equals();
    test_resume_needs_the_whole_reservation_and_emits_status_text();
    test_capacity_status_text_is_rate_limited();
    test_renewals_continue_while_a_rule_is_suspended();
    test_one_shot_pull_is_answered_from_spare_budget_not_the_reserve();
    test_dropper_row_wildcard_state_rule_is_budgeted_per_row();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
