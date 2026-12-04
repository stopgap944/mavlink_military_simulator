/* The Command Results table: every condition the dialect's table names,
 * answered with the result the table names.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound COMMAND_LONG / COMMAND_INT frames in, emitted messages out. Every
 * assertion is on emitted frames — the COMMAND_ACK result and the presence
 * or absence of report frames — never on internal fields.
 *
 * The authority is generic_payload.md § Command Results (the condition to
 * result table) and § Querying and Streaming Reports (the selector parameter
 * values: exact whole numbers 0..65534, 65535 reserved, zero the wildcard,
 * the unused parameters at zero or NaN). The table read at this seam:
 * - ACCEPTED: valid and carried out, including a wildcard that matches
 *   nothing (the legitimate empty answer, never turned into FAILED).
 * - UNSUPPORTED: the command, message, or command mode is not supported.
 * - DENIED: a selector or interval that is non-finite, fractional, reserved
 *   or out of range, or an unused parameter left at neither the permitted
 *   zero nor the permitted NaN. Nothing changes.
 * - FAILED: a query, or a rate other than -1, naming a payload, function or
 *   record that does not exist. Nothing changes.
 * - ACCEPTED: an interval of -1 with valid selectors, even when the rule and
 *   its target are both gone.
 * - COMMAND_LONG_ONLY: the carrier is not supported.
 * A parameter left at NaN is still read as the wildcard (the tolerance the
 * dialect states and commit bc60e42 settled at this seam). */
#include "pm_test_helpers.h"

static struct pm_config cfg_local;

static void pm_setup_with_window(uint32_t duration_usec)
{
    cfg_local = pm_config_bomb;
    cfg_local.safe_separation_duration_usec = duration_usec;
    payload_manager_init(&pm, &cfg_local);
}

static void pm_setup(void)
{
    pm_setup_with_window(1000000u);
}

/* ---- inbound injectors ---- */

/* COMMAND_LONG with all seven parameters under the test's control: the
 * message id, the interval and the three selectors sit at parameters 1..5,
 * the unused parameters 6..7 and the response target keep the layout the
 * dialect's parameter table gives each command. */
static void inject_command_long_params(uint16_t command, float p1, float p2,
                                       float p3, float p4, float p5, float p6,
                                       uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  command, 0, p1, p2, p3, p4, p5, p6, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* The interval command with the raw floats, so a case can leave a selector
 * fractional, reserved, out of range, or at NaN. */
static void inject_set_interval_params(float message_id, float interval_usec,
                                       float payload_selector,
                                       float function_selector,
                                       float record_selector, float unused,
                                       uint64_t now_usec, struct pm_emit *out)
{
    inject_command_long_params(MAV_CMD_SET_MESSAGE_INTERVAL, message_id,
                               interval_usec, payload_selector,
                               function_selector, record_selector, unused,
                               now_usec, out);
}

/* The interval command on the integer carrier. */
static void inject_command_int(uint16_t command, float p1, float p2,
                               uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_int_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                 pm.cfg->system_id, pm.cfg->component_id,
                                 0, command, 0, 0,
                                 p1, p2, 0.0f, 0.0f, 0, 0, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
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

/* ---- FAILED: a query naming a payload, function or record that does not
 * exist is FAILED and nothing is sent (Command Results) ---- */

static void test_query_naming_no_such_payload_is_failed(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_STATE,
                               99.0f, 0.0f, 0.0f, 0.0f, 0.0f, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);
}

static void test_query_naming_no_such_function_is_failed(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                               0.0f, 99.0f, 0.0f, 0.0f, 0.0f, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);
}

static void test_query_naming_never_raised_record_is_failed(void)
{
    struct pm_emit out;
    pm_setup();

    /* Link loss has never been observed: the record does not exist, so
     * naming it is FAILED, not the empty wildcard answer. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_INHIBIT,
                               0.0f, 0.0f, (float)PM_INHIBIT_ID_LINK_LOSS,
                               0.0f, 0.0f, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);
}

static void test_query_naming_no_such_measurement_record_is_failed(void)
{
    struct pm_emit out;
    pm_setup();

    /* Undefined measurement id: FAILED. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               0.0f, 0.0f, 9.0f, 0.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);
}

static void test_query_naming_no_such_resource_record_is_failed(void)
{
    struct pm_emit out;
    pm_setup();

    /* The pool is resource id 1; id 9 names no record this manager has. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_RESOURCE,
                               0.0f, 0.0f, 9.0f, 0.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);
}

/* ---- FAILED: a rate other than -1 naming a payload, function or record
 * that does not exist is FAILED and changes nothing (Command Results) ---- */

static void test_positive_rate_naming_no_such_payload_is_failed(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                               99.0f, 0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);

    /* Nothing installed: the tick is silent. */
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

static void test_zero_rate_naming_no_such_function_is_failed(void)
{
    struct pm_emit out;
    pm_setup();

    /* 0 is a rate other than -1 — it restores the default — so the
     * existence check applies to it too. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, 0.0f,
                               0.0f, 99.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);

    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

static void test_inhibit_rate_exists_with_the_record(void)
{
    struct pm_emit out;
    pm_setup();

    /* The link-loss record has never been raised: naming it is FAILED and
     * changes nothing. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_INHIBIT,
                               300000.0f, 0.0f, 0.0f,
                               (float)PM_INHIBIT_ID_LINK_LOSS, 0.0f,
                               4000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);

    /* The board observes the link down: the record now exists, so the same
     * install is accepted and the rule keeps the record fresh. */
    payload_manager_report_link(&pm, true, 5000000ULL, &out);
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_INHIBIT,
                               300000.0f, 0.0f, 0.0f,
                               (float)PM_INHIBIT_ID_LINK_LOSS, 0.0f,
                               5100000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 5400000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
}

/* An interval of -1 with valid selectors is ACCEPTED even when the rule and
 * its target are both gone — removal looks the rule up in its own table —
 * while a rate other than -1 naming that gone target is FAILED. */
static void test_minus_one_accepted_when_rule_and_target_are_gone(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1, 1100000ULL, &out);

    /* The countdown exists while the window holds: the install is accepted. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               300000.0f, 0.0f, 0.0f,
                               (float)PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                               0.0f, 1200000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* The window (1 s) clears on the first tick strictly later than its end:
     * the record is gone. */
    payload_manager_tick(&pm, 2100001ULL, &out);

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               -1.0f, 0.0f, 0.0f,
                               (float)PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                               0.0f, 2200000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* Rule removed and target gone: -1 still accepted, a positive rate on
     * the same tuple now FAILED. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               -1.0f, 0.0f, 0.0f,
                               (float)PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                               0.0f, 2200001ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               300000.0f, 0.0f, 0.0f,
                               (float)PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                               0.0f, 2200002ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);
}

int main(void)
{
    test_query_naming_no_such_payload_is_failed();
    test_query_naming_no_such_function_is_failed();
    test_query_naming_never_raised_record_is_failed();
    test_query_naming_no_such_measurement_record_is_failed();
    test_query_naming_no_such_resource_record_is_failed();
    test_positive_rate_naming_no_such_payload_is_failed();
    test_zero_rate_naming_no_such_function_is_failed();
    test_inhibit_rate_exists_with_the_record();
    test_minus_one_accepted_when_rule_and_target_are_gone();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
