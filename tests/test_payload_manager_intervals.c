#include <stdio.h>
#include <string.h>

#include "payload_manager.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (cond) { \
        printf("PASS: %s\n", #cond); \
    } else { \
        printf("FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
        g_failures++; \
    } \
} while (0)

#define TEST_REQ_SYSTEM_ID    1
#define TEST_REQ_COMPONENT_ID 0

/* Selector parameters arrive as floats. The dialect lets a client leave an
 * unused one at NaN and says the receiver reads it as 0; NAN builds the case
 * the client actually sends. */
#define NAN_PARAM (0.0f / 0.0f)

static struct payload_manager pm;

static void pm_setup(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
}

/* MAV_CMD_SET_MESSAGE_INTERVAL from the client. The dialect puts the message
 * id in parameter 1 and the interval in parameter 2, then the same selectors
 * the one-shot request uses, shifted by one: payload_id, function_id, record
 * selector. */
static void inject_set_interval(uint32_t message_id, float interval_usec,
                               uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  MAV_CMD_SET_MESSAGE_INTERVAL, 0,
                                  (float)message_id, interval_usec,
                                  0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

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

static void inject_command_long(uint16_t command, float p1, uint64_t now_usec,
                               struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  command, 0, p1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* The same command on the integer carrier. */
static void inject_command_int(uint16_t command, float p1, float p2,
                              uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_int_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                 pm_config_bomb.system_id, pm_config_bomb.component_id,
                                 0, command, 0, 0,
                                 p1, p2, 0.0f, 0.0f, 0, 0, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static uint8_t emit_count(const struct pm_emit *out, uint32_t msgid)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            n++;
        }
    }
    return n;
}

static const mavlink_message_t *emit_first(const struct pm_emit *out, uint32_t msgid)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            return &out->msgs[i];
        }
    }
    return NULL;
}

static uint8_t emit_count_for_function(const struct pm_emit *out, uint32_t msgid,
                                       uint16_t function_id)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != msgid) {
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

static uint8_t emit_count_info_for_function(const struct pm_emit *out,
                                           uint16_t function_id)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INFO) {
            continue;
        }
        mavlink_payload_info_t info;
        mavlink_msg_payload_info_decode(&out->msgs[i], &info);
        if (info.function_id == function_id) {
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

/* Cycle 1: a positive interval installs a schedule the tick then keeps. */
static void test_installed_interval_streams_one_function_on_the_tick(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    /* The command is acknowledged; the ack does not delimit reports. */
    CHECK(out.count == 1);
    CHECK(ack_of(&out).command == MAV_CMD_SET_MESSAGE_INTERVAL);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    CHECK(ack_of(&out).target_system == TEST_REQ_SYSTEM_ID);
    CHECK(ack_of(&out).target_component == TEST_REQ_COMPONENT_ID);

    payload_manager_tick(&pm, 1249999ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 1) == 1);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 2) == 0);

    payload_manager_tick(&pm, 1499999ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 1) == 1);
    const mavlink_message_t *scheduled = emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_STATE);
    CHECK(scheduled != NULL);
    if (scheduled == NULL) {
        return;
    }
    mavlink_payload_state_t st;
    mavlink_msg_payload_state_decode(scheduled, &st);
    CHECK(st.payload_id == 11);
    /* Each scheduled report is a new observation: its own time and sequence. */
    CHECK(st.observation_time_usec == 1500000ULL);
    CHECK(st.report_sequence == 2);
}

/* Wildcard selectors install one rule that covers every Function this payload
 * has. */
static void test_wildcard_rule_streams_every_matching_function(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f, 2000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 1) == 1);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 2) == 1);
}

/* A wildcard that matches nothing is accepted and produces no reports. */
static void test_wildcard_matching_nothing_is_accepted_and_silent(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  99.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* Installing where the same message id and the same full selector tuple
 * already sits replaces it rather than accumulating a second stream. */
static void test_reinstalling_the_same_rule_replaces_it(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 1) == 1);

    /* The replaced 500 ms schedule is gone: this tick carries one copy, not
     * the two an accumulated second stream would have produced. */
    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 1) == 1);
}

/* A different selector tuple is a different rule, and so is a different
 * message id: each keeps its own schedule. */
static void test_different_tuples_are_separate_rules(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 500000.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_INFO, 500000.0f,
                                  11.0f, 0.0f, 0.0f, 1000000ULL, &out);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
    CHECK(emit_count_info_for_function(&out, 1) == 1);
    CHECK(emit_count_info_for_function(&out, 2) == 1);
}

/* Removal silences the stream. */
static void test_removal_silences_the_stream(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 1) == 1);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, -1.0f,
                                  11.0f, 1.0f, 0.0f, 1300000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1550000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    payload_manager_tick(&pm, 1800000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* Removal looks the rule up in the table, so removing what is not there is
 * accepted, twice over, and leaves the rules that are there alone. */
static void test_removal_takes_only_the_identical_rule(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, -1.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, -1.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 1) == 1);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 2) == 0);
}

/* An interval of 0 restores this payload type's default for that report: the
 * rate the configuration table carries, not silence. */
static void test_restoring_the_default_streams_at_the_default_rate(void)
{
    struct pm_emit out;
    struct pm_config cfg = pm_config_bomb;
    cfg.default_interval_usec[PM_STREAM_STATE] = 400000u;
    payload_manager_init(&pm, &cfg);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 100000.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    payload_manager_tick(&pm, 1100000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 2) == 1);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 0.0f,
                                  11.0f, 2.0f, 0.0f, 1100000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* The 100 ms schedule is gone... */
    payload_manager_tick(&pm, 1200000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 2) == 0);
    /* ...and the report is back on the payload type's own 400 ms default. */
    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 2) == 1);
}

/* The bomb declares no default stream, so restoring the default silences. */
static void test_restoring_the_default_silences_an_unsolicited_report(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 0.0f,
                                  11.0f, 1.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* A command the manager knows, carried on the integer carrier, is answered
 * with the defined long-only result rather than dropped, and installs
 * nothing: the client retries once on the long carrier. */
static void test_integer_carrier_is_answered_long_only(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_int(MAV_CMD_SET_MESSAGE_INTERVAL,
                       (float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                       1000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).command == MAV_CMD_SET_MESSAGE_INTERVAL);
    CHECK(ack_of(&out).result == MAV_RESULT_COMMAND_LONG_ONLY);
    CHECK(ack_of(&out).target_system == TEST_REQ_SYSTEM_ID);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    inject_command_int(MAV_CMD_REQUEST_MESSAGE,
                       (float)MAVLINK_MSG_ID_PAYLOAD_STATE, 0.0f,
                       1300000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_COMMAND_LONG_ONLY);
}

/* An unrecognised command is answered unsupported on either carrier. */
static void test_unrecognised_command_is_answered_unsupported(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_MAVLINK_M_STORE_SAFE, 0.0f, 1000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).command == MAV_CMD_MAVLINK_M_STORE_SAFE);
    CHECK(ack_of(&out).result == MAV_RESULT_UNSUPPORTED);

    inject_command_int(MAV_CMD_MAVLINK_M_STORE_SAFE, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_UNSUPPORTED);
}

/* An interval for a message this manager does not stream is unsupported and
 * changes nothing. */
static void test_interval_for_a_message_not_streamed_is_unsupported(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval(MAVLINK_MSG_ID_ATTITUDE, 250000.0f, 1000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_UNSUPPORTED);

    payload_manager_tick(&pm, 1000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_HEARTBEAT) == 1);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(out.count == 0);
}

/* An interval command naming a record-level report is a rule the client can
 * install now, keyed by that record selector, even though the report itself
 * arrives with the tickets below this one. */
static void test_record_level_interval_is_accepted(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 300000.0f,
                                  11.0f, 0.0f, 1.0f, 1000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 300000.0f,
                                  11.0f, 0.0f, 2.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1300000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
}

/* An unused selector left at NaN reads as 0, which is the wildcard. */
static void test_nan_unused_selector_reads_as_wildcard(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 0.0f, NAN_PARAM, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
}

/* A streamed catalogue status is not an answer to anyone: no request key,
 * broadcast target. */
static void test_catalogue_status_stream_is_broadcast(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, 500000.0f,
                        1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) == 1);
    const mavlink_message_t *m = emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS);
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    mavlink_payload_catalogue_status_t cs;
    mavlink_msg_payload_catalogue_status_decode(m, &cs);
    CHECK(cs.request_id == 0);
    CHECK(cs.requester_system_id == 0);
    CHECK(cs.target_system == 0);
    CHECK(cs.target_component == 0);
    CHECK(cs.catalogue_state == PAYLOAD_CATALOGUE_STATE_UNAVAILABLE);
}

/* The table is inspected on every tick, so a rule installed long after boot
 * schedules on the next tick with no restart. */
static void test_rule_installed_later_takes_effect_without_a_restart(void)
{
    struct pm_emit out;
    pm_setup();

    payload_manager_tick(&pm, 1000000ULL, &out);
    CHECK(out.count == 1);
    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(out.count == 0);
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(out.count == 1);
    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(out.count == 0);

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_INFO, 300000.0f, 2500000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 2800000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
}

/* No capacity is budgeted here: an install that fills and overflows the
 * fixed table is still accepted, and the newest rule still schedules. */
static void test_overflowed_rule_table_still_answers_accepted(void)
{
    struct pm_emit out;
    pm_setup();

    bool all_accepted = true;
    for (uint16_t function_selector = 1;
         function_selector <= PM_MAX_STREAM_RULES; function_selector++) {
        inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                      99.0f, (float)function_selector, 0.0f,
                                      1000000ULL, &out);
        if (ack_of(&out).result != MAV_RESULT_ACCEPTED) {
            all_accepted = false;
        }
    }
    CHECK(all_accepted);

    /* One rule more than the table holds: still accepted, and it schedules. */
    inject_set_interval_selectors(MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                                  11.0f, 2.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 1);
    CHECK(emit_count_for_function(&out, MAVLINK_MSG_ID_PAYLOAD_STATE, 2) == 1);
}

int main(void)
{
    test_installed_interval_streams_one_function_on_the_tick();
    test_wildcard_rule_streams_every_matching_function();
    test_wildcard_matching_nothing_is_accepted_and_silent();
    test_reinstalling_the_same_rule_replaces_it();
    test_different_tuples_are_separate_rules();
    test_removal_silences_the_stream();
    test_removal_takes_only_the_identical_rule();
    test_restoring_the_default_streams_at_the_default_rate();
    test_restoring_the_default_silences_an_unsolicited_report();
    test_integer_carrier_is_answered_long_only();
    test_unrecognised_command_is_answered_unsupported();
    test_interval_for_a_message_not_streamed_is_unsupported();
    test_record_level_interval_is_accepted();
    test_nan_unused_selector_reads_as_wildcard();
    test_catalogue_status_stream_is_broadcast();
    test_rule_installed_later_takes_effect_without_a_restart();
    test_overflowed_rule_table_still_answers_accepted();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}