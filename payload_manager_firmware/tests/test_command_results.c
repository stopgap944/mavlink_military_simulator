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

/* COMMAND_LONG with all seven parameters under the test's control, including
 * parameter 7 (the Response target), which inject_command_long_params fixes at
 * zero. */
static void inject_command_long_full(uint16_t command, float p1, float p2, float p3,
                                     float p4, float p5, float p6, float p7,
                                     uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  command, 0, p1, p2, p3, p4, p5, p6, p7);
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

static void test_query_naming_never_raised_record_is_accepted_empty(void)
{
    struct pm_emit out;
    pm_setup();

    /* Link loss has never been observed: the record is defined for the
     * epoch and holds nothing, so naming it is the empty ACCEPTED answer,
     * not FAILED — § Command Results reserves FAILED for a record this
     * manager has never defined, and the pull above answers nothing. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_INHIBIT,
                               0.0f, 0.0f, (float)PM_INHIBIT_ID_LINK_LOSS,
                               0.0f, 0.0f, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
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

/* ---- § Command Results reserves FAILED for a record that does not exist. The
 * safe-separation countdown record exists for the whole Instance epoch; with no
 * Activation in flight it is simply not reporting right now, which § Incomplete
 * Exchanges treats as "not current", not "absent". So a query naming that
 * measurement id explicitly, outside its window, answers ACCEPTED with no
 * reports — the same legitimate empty answer a wildcard matching nothing
 * gets — and NOT FAILED. Distinguished from the test above: id 9 names no
 * record at all (FAILED); the countdown id names one that exists but is
 * currently quiet (ACCEPTED, no reports).
 */
static void test_named_measurement_outside_window_is_accepted_not_failed(void)
{
    struct pm_emit out;
    pm_setup();

    /* No Activation has run: the window is closed, the countdown is not
     * reporting, but the record itself exists for the epoch. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               0.0f, 0.0f,
                               (float)PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                               0.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    CHECK(!(ack_of(&out).result == MAV_RESULT_FAILED));
}

static void test_resource_pull_naming_a_foreign_resource_id_answers_the_pool(void)
{
    struct pm_emit out;
    pm_setup();

    /* The pool is resource id 1; id 9 names no pool this Payload has, yet
     * §6's one known deviation says a PAYLOAD_RESOURCE pull ignores the
     * record selector: the pull answers its pool rather than FAILED. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_RESOURCE,
                               0.0f, 0.0f, 9.0f, 0.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 2);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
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

    /* The link-loss record is defined for the whole epoch whether or not
     * it is raised: naming it is accepted, and the rule reports nothing
     * until the record holds something. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_INHIBIT,
                               300000.0f, 0.0f, 0.0f,
                               (float)PM_INHIBIT_ID_LINK_LOSS, 0.0f,
                               4000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 4400000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);

    /* The board observes the link down: the record reports now, and the
     * rule installed above keeps it fresh. */
    payload_manager_report_link(&pm, true, 5000000ULL, &out);
    payload_manager_tick(&pm, 5400000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
}

/* An interval of -1 with valid selectors is ACCEPTED even when its target has
 * nothing left to report — removal looks the rule up in its own table — while a
 * rate other than -1 naming a record this Instance never had is FAILED. The
 * countdown record exists for the epoch, so a positive rate on it stays
 * ACCEPTED after the window closes; only an undefined measurement id is FAILED. */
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
     * the countdown stops reporting, but the record still exists. */
    payload_manager_tick(&pm, 2100001ULL, &out);

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               -1.0f, 0.0f, 0.0f,
                               (float)PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                               0.0f, 2200000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* Removal is always accepted whatever the target reports. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               -1.0f, 0.0f, 0.0f,
                               (float)PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                               0.0f, 2200001ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* The record exists for the epoch, so a positive rate on it past the window
     * is still ACCEPTED — it will report again the next time the window opens. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               300000.0f, 0.0f, 0.0f,
                               (float)PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                               0.0f, 2200002ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    /* A positive rate naming a measurement id this Instance never had is the
     * genuinely absent case: FAILED (§ Command Results), proving the fix did not
     * collapse FAILED into the empty-ACCEPTED answer. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               300000.0f, 0.0f, 0.0f, 9.0f, 0.0f,
                               2200003ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_FAILED);
}

/* ---- DENIED: a selector or interval that is non-finite, fractional,
 * reserved or out of range, or an unused parameter left at neither the
 * permitted zero nor the permitted NaN (Command Results; selector parameter
 * values from Querying and Streaming Reports). Nothing changes. ---- */

/* The standard infinity, literal like NAN_PARAM so the suite keeps avoiding
 * math.h. */
#define INF_PARAM (1.0f / 0.0f)

static void test_fractional_selector_is_denied(void)
{
    struct pm_emit out;
    pm_setup();

    /* Selector parameters are exact whole numbers: a query with a
     * fractional Function selector is DENIED and sends nothing. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_STATE,
                               0.0f, 1.5f, 0.0f, 0.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    /* The interval command, same condition: DENIED and nothing changes. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                               0.0f, 2.5f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

static void test_reserved_selector_is_denied(void)
{
    struct pm_emit out;
    pm_setup();

    /* 65535 is reserved by the dialect. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_STATE,
                               65535.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                               5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                               0.0f, 65535.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

static void test_out_of_range_selector_is_denied(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_STATE,
                               70000.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                               5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                               0.0f, -3.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

static void test_fractional_interval_is_denied(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE,
                               250000.5f, 11.0f, 1.0f, 0.0f, 0.0f,
                               1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

static void test_non_finite_interval_is_denied(void)
{
    struct pm_emit out;
    pm_setup();

    /* +Inf is a non-finite interval. NaN has no reading here either: the
     * wildcard tolerance belongs to the selector parameters, not to the
     * interval. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, INF_PARAM,
                               11.0f, 1.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, NAN_PARAM,
                               11.0f, 1.0f, 0.0f, 0.0f, 1000001ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

static void test_unused_parameter_left_dirty_is_denied(void)
{
    struct pm_emit out;
    pm_setup();

    /* MAV_CMD_REQUEST_MESSAGE leaves parameters 5 and 6 unused: zero is
     * permitted (no NaN for a query's spares) — anything else is DENIED and
     * sends nothing. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                               0.0f, 0.0f, 0.0f, 7.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                               0.0f, 0.0f, 0.0f, 0.0f, 7.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    /* MAV_CMD_SET_MESSAGE_INTERVAL leaves parameter 6 unused, zero or NaN:
     * DENIED here, and nothing changes. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                               0.0f, 0.0f, 0.0f, 7.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* ---- § Querying and Streaming Reports names each parameter's permitted value
 * per command (the selector table). Two positions the manager did not police:
 * the Response target (parameter 7), which is "zero" for both commands, and
 * MAV_CMD_REQUEST_MESSAGE's unused parameters 5 and 6, which are "zero" only —
 * unlike MAV_CMD_SET_MESSAGE_INTERVAL's spare parameter 6, which the table
 * alone reads "zero or NaN". A nonzero target or a NaN in a REQUEST spare is
 * DENIED and sends nothing; the controls show zero and the SET spare's NaN are
 * still accepted, so the check does not over-deny.
 */
static void test_request_message_nan_in_unused_parameter_is_denied(void)
{
    struct pm_emit out;
    pm_setup();

    /* REQUEST_MESSAGE parameter 5 is an unused parameter: zero, not NaN. */
    inject_command_long_full(MAV_CMD_REQUEST_MESSAGE,
                             (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                             0.0f, 0.0f, 0.0f, NAN_PARAM, 0.0f, 0.0f,
                             5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    /* Parameter 6, the other REQUEST spare, likewise. */
    inject_command_long_full(MAV_CMD_REQUEST_MESSAGE,
                             (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                             0.0f, 0.0f, 0.0f, 0.0f, NAN_PARAM, 0.0f,
                             5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    /* Control: zeros in both spares is the accepted query. */
    inject_command_long_full(MAV_CMD_REQUEST_MESSAGE,
                             (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                             5000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
}

static void test_nonzero_response_target_is_denied(void)
{
    struct pm_emit out;
    pm_setup();

    /* The Response target is parameter 7 and must be zero for a query. */
    inject_command_long_full(MAV_CMD_REQUEST_MESSAGE,
                             (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 9.0f,
                             5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    /* A NaN target is not zero either. */
    inject_command_long_full(MAV_CMD_REQUEST_MESSAGE,
                             (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f, NAN_PARAM,
                             5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);

    /* And for the interval command: a nonzero target is DENIED, nothing set. */
    inject_command_long_full(MAV_CMD_SET_MESSAGE_INTERVAL,
                             (float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                             0.0f, 0.0f, 0.0f, 0.0f, 9.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_DENIED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    /* Control: a zero target on the interval command is accepted and installs. */
    inject_command_long_full(MAV_CMD_SET_MESSAGE_INTERVAL,
                             (float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
}

/* ---- ACCEPTED: a wildcard that matches nothing is the legitimate empty
 * answer — accepted, no reports, never turned into FAILED ---- */

static void test_wildcard_query_matching_nothing_is_accepted(void)
{
    struct pm_emit out;
    pm_setup();

    /* No inhibit raised, no window open: the wildcard queries are ACCEPTED
     * with no reports — the same empty answer naming one of those quiet
     * records gets; only an id this manager never defined is FAILED. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_INHIBIT,
                               0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 5000001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
}

static void test_wildcard_rate_matching_nothing_is_accepted_and_installs(void)
{
    struct pm_emit out;
    pm_setup();

    /* Nothing to stream yet: ACCEPTED, and the rule is installed anyway —
     * a positive interval schedules records that appear later. */
    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,
                               300000.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                               4000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, 4300000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);

    /* The window opens: the wildcard rule streams the countdown now. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1, 5000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1, 5100000ULL, &out);
    payload_manager_tick(&pm, 6000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 2);
}

/* ---- A parameter left at NaN is still read as the wildcard (dialect
 * tolerance, settled at this seam by commit bc60e42) ---- */

static void test_nan_parameters_are_still_the_wildcard(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_PAYLOAD_STATE,
                               NAN_PARAM, NAN_PARAM, NAN_PARAM,
                               0.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);

    inject_set_interval_params((float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                               0.0f, 0.0f, NAN_PARAM, NAN_PARAM,
                               1000000ULL, &out);
    CHECK(ack_of(&out).result == MAV_RESULT_ACCEPTED);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
}

/* ---- UNSUPPORTED and the carrier-only result keep their current meaning ---- */

static void test_unsupported_and_carrier_only_keep_their_meaning(void)
{
    struct pm_emit out;
    pm_setup();

    /* A message this manager cannot produce: UNSUPPORTED, nothing else. */
    inject_command_long_params(MAV_CMD_REQUEST_MESSAGE,
                               (float)MAVLINK_MSG_ID_ATTITUDE,
                               0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 5000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_UNSUPPORTED);

    /* A command the manager knows, on the integer carrier: the defined
     * long-only answer, and nothing installs. */
    inject_command_int(MAV_CMD_SET_MESSAGE_INTERVAL,
                       (float)MAVLINK_MSG_ID_PAYLOAD_STATE, 250000.0f,
                       1000000ULL, &out);
    CHECK(out.count == 1);
    CHECK(ack_of(&out).result == MAV_RESULT_COMMAND_LONG_ONLY);
    payload_manager_tick(&pm, 1250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

int main(void)
{
    test_query_naming_no_such_payload_is_failed();
    test_query_naming_no_such_function_is_failed();
    test_query_naming_never_raised_record_is_accepted_empty();
    test_query_naming_no_such_measurement_record_is_failed();
    test_named_measurement_outside_window_is_accepted_not_failed();
    test_resource_pull_naming_a_foreign_resource_id_answers_the_pool();
    test_positive_rate_naming_no_such_payload_is_failed();
    test_zero_rate_naming_no_such_function_is_failed();
    test_inhibit_rate_exists_with_the_record();
    test_minus_one_accepted_when_rule_and_target_are_gone();
    test_fractional_selector_is_denied();
    test_reserved_selector_is_denied();
    test_out_of_range_selector_is_denied();
    test_fractional_interval_is_denied();
    test_non_finite_interval_is_denied();
    test_unused_parameter_left_dirty_is_denied();
    test_request_message_nan_in_unused_parameter_is_denied();
    test_nonzero_response_target_is_denied();
    test_wildcard_query_matching_nothing_is_accepted();
    test_wildcard_rate_matching_nothing_is_accepted_and_installs();
    test_nan_parameters_are_still_the_wildcard();
    test_unsupported_and_carrier_only_keep_their_meaning();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
