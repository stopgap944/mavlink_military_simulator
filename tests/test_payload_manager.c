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

/* The dialect's unused-parameter marker: the standard NaN literal avoids a
 * math.h dependency, the same way the intervals suite builds it. */
#define NAN_PARAM (0.0f / 0.0f)

static struct payload_manager pm;

static void pm_setup(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
}

/* Send a COMMAND_LONG from the client, addressed to this manager. */
static void inject_command_long(uint16_t command, float p1, float p2, float p3,
                                uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  command, 0, p1, p2, p3, 0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static bool find_payload_info(const struct pm_emit *out, uint16_t function_id,
                              mavlink_payload_info_t *info)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INFO) {
            continue;
        }
        mavlink_msg_payload_info_decode(&out->msgs[i], info);
        if (info->function_id == function_id) {
            return true;
        }
    }
    return false;
}

static bool label_is(const char *field, const char *want)
{
    return strncmp(field, want, MAVLINK_MSG_PAYLOAD_INFO_FIELD_FUNCTION_LABEL_LEN) == 0;
}

/* Count emitted messages of one kind. */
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

/* First emitted message of one kind, or NULL. */
static const mavlink_message_t *emit_first(const struct pm_emit *out, uint32_t msgid)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            return &out->msgs[i];
        }
    }
    return NULL;
}

static void test_heartbeat_keeps_generic_identity(void)
{
    struct pm_emit out;
    pm_setup();

    payload_manager_tick(&pm, 999999, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_HEARTBEAT) == 0);

    payload_manager_tick(&pm, 1000000, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_HEARTBEAT) == 1);

    payload_manager_tick(&pm, 1999999, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_HEARTBEAT) == 0);

    payload_manager_tick(&pm, 2000000, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_HEARTBEAT) == 1);

    const mavlink_message_t *m = emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT);
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    mavlink_heartbeat_t hb;
    mavlink_msg_heartbeat_decode(m, &hb);
    CHECK(hb.type == MAV_TYPE_GENERIC);
    CHECK(hb.autopilot == MAV_AUTOPILOT_INVALID);
    CHECK(hb.system_status == MAV_STATE_ACTIVE);
}

static void test_heartbeat_custom_mode_mirrors_activation_state(void)
{
    struct pm_emit out;
    pm_setup();

    payload_manager_tick(&pm, 1000000, &out);

    const mavlink_message_t *m = emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT);
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    mavlink_heartbeat_t hb;
    mavlink_msg_heartbeat_decode(m, &hb);
    /* All bomb Functions boot disarmed; the mirror shows the most advanced
     * activation state across Functions, which is DISARMED. */
    CHECK(hb.custom_mode == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

static void test_wildcard_payload_info_returns_one_record_per_function(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        0.0f, 0.0f, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);

    mavlink_payload_info_t info;

    CHECK(find_payload_info(&out, 1, &info));
    CHECK(info.payload_id == 11);
    CHECK(info.function_type == PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED);
    CHECK(info.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_SINGLE);
    /* arm | disarm | activate | deactivate | reset | self-test | resource |
     * inhibit | measurement — the last two advertised by the inhibition
     * ticket, reversing the earlier decision to leave both capabilities off */
    CHECK(info.capability_flags == 511u);
    CHECK(label_is(info.function_label, "command-detonate"));

    CHECK(find_payload_info(&out, 2, &info));
    CHECK(info.function_type == PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED);
    CHECK(info.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_SINGLE);
    /* the above plus self-activating; proximity can stop on its own account */
    CHECK(info.capability_flags == 1023u);
    CHECK(label_is(info.function_label, "proximity"));
}

static void test_every_function_advertises_deactivate(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        0.0f, 0.0f, 5000000ULL, &out);

    mavlink_payload_info_t info;
    CHECK(find_payload_info(&out, 1, &info));
    CHECK((info.capability_flags & PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE) != 0);
    CHECK(find_payload_info(&out, 2, &info));
    CHECK((info.capability_flags & PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE) != 0);
}

static void test_payload_info_carries_identity_time_basis_and_labels(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        0.0f, 0.0f, 5000000ULL, &out);

    mavlink_payload_info_t info;
    CHECK(find_payload_info(&out, 1, &info));
    CHECK(info.observation_time_usec == 5000000ULL);
    CHECK(info.time_basis == PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC);
    CHECK(info.original_system_id == pm_config_bomb.system_id);
    CHECK(info.original_component_id == pm_config_bomb.component_id);
    CHECK(info.payload_category == PAYLOAD_CATEGORY_EFFECTOR);
    CHECK(strncmp(info.payload_label, "bomb",
                  MAVLINK_MSG_PAYLOAD_INFO_FIELD_PAYLOAD_LABEL_LEN) == 0);
}

static void test_specific_function_selector_returns_that_record(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        0.0f, 2.0f, 2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 1);
    mavlink_payload_info_t info;
    CHECK(find_payload_info(&out, 2, &info));
    CHECK(!find_payload_info(&out, 1, &info));
}

static void test_selector_naming_nothing_returns_no_record(void)
{
    struct pm_emit out;
    pm_setup();

    /* A function this payload does not have. */
    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        0.0f, 99.0f, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);

    /* A payload this manager does not present. */
    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        12.0f, 0.0f, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 0);
}

/* The dialect lets a client leave an unused command parameter at NaN and says
 * the receiver reads it as 0, the wildcard at every selector level. The
 * interval command settled NaN before converting it from the start; the
 * request-message path converted its selectors raw. This pins the defined
 * behaviour for both commands, at the selector levels and the message id. */
static void test_request_message_nan_params_read_as_zero(void)
{
    struct pm_emit out;
    pm_setup();

    /* Selectors left at NaN read as the wildcard. */
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id,
                                  pm_config_bomb.component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  (float)MAVLINK_MSG_ID_PAYLOAD_INFO,
                                  NAN_PARAM, NAN_PARAM, NAN_PARAM,
                                  0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    mavlink_command_ack_t ack;
    mavlink_msg_command_ack_decode(emit_first(&out, MAVLINK_MSG_ID_COMMAND_ACK), &ack);
    CHECK(ack.result == MAV_RESULT_ACCEPTED);

    /* NaN on the requested message id settles to 0 like any other parameter,
     * and 0 names no report this manager can produce. */
    inject_command_long(MAV_CMD_REQUEST_MESSAGE, NAN_PARAM,
                        0.0f, 0.0f, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);
    mavlink_msg_command_ack_decode(emit_first(&out, MAVLINK_MSG_ID_COMMAND_ACK), &ack);
    CHECK(ack.result == MAV_RESULT_UNSUPPORTED);
}

static void test_catalogue_status_counts_state_and_digest(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE,
                        MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
                        0.0f, 0.0f, 3000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) == 1);

    const mavlink_message_t *m = emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS);
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    mavlink_payload_catalogue_status_t cs;
    mavlink_msg_payload_catalogue_status_decode(m, &cs);

    /* How many payloads and functions a complete enumeration should reach. */
    CHECK(cs.payload_count == 1);
    CHECK(cs.function_count == 2);
    /* No catalogue on the bench: clients fall back to PAYLOAD_INFO. */
    CHECK(cs.catalogue_state == PAYLOAD_CATALOGUE_STATE_UNAVAILABLE);
    bool digest_unfilled = true;
    for (int i = 0; i < MAVLINK_MSG_PAYLOAD_CATALOGUE_STATUS_FIELD_DEFINITION_MANIFEST_SHA256_LEN; i++) {
        if (cs.definition_manifest_sha256[i] != 0) {
            digest_unfilled = false;
        }
    }
    CHECK(digest_unfilled);
    CHECK(cs.time_basis == PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC);
    CHECK(cs.observation_time_usec == 3000000ULL);
    CHECK(cs.original_system_id == pm_config_bomb.system_id);
    CHECK(cs.original_component_id == pm_config_bomb.component_id);
    /* The answer goes back to the client that asked. */
    CHECK(cs.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(cs.requester_component_id == TEST_REQ_COMPONENT_ID);
    CHECK(cs.target_system == TEST_REQ_SYSTEM_ID);
    CHECK(cs.target_component == TEST_REQ_COMPONENT_ID);
}

static bool find_payload_state(const struct pm_emit *out, uint16_t function_id,
                               mavlink_payload_state_t *st)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_msg_payload_state_decode(&out->msgs[i], st);
        if (st->function_id == function_id) {
            return true;
        }
    }
    return false;
}

static void test_request_state_returns_one_fresh_copy(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_STATE,
                        0.0f, 1.0f, 4000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 1);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.payload_id == 11);
    CHECK(st.observation_time_usec == 4000000ULL);
    CHECK(st.time_basis == PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC);
    CHECK(st.valid_for_msec == 1000);
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_AVAILABLE);
    CHECK(st.health == PAYLOAD_HEALTH_NOMINAL);
    CHECK(st.data_quality == PAYLOAD_DATA_QUALITY_NOMINAL);
    /* Command-detonate does not self-activate, and must say DISABLED, not 0. */
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_DISABLED);
    CHECK(st.report_sequence == 1);
}

static void test_state_wildcard_reports_every_function(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_STATE,
                        0.0f, 0.0f, 4000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_DISABLED);
    CHECK(find_payload_state(&out, 2, &st));
    /* Proximity may detonate on its own while armed. */
    CHECK(st.self_activation == PAYLOAD_SELF_ACTIVATION_ENABLED);

    /* A function this payload does not have gets no fabricated report. */
    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_STATE,
                        0.0f, 99.0f, 4000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

static void test_repeated_state_request_is_fresher(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_STATE,
                        0.0f, 1.0f, 4000000ULL, &out);
    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_STATE,
                        0.0f, 1.0f, 4500000ULL, &out);

    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.observation_time_usec == 4500000ULL);
    CHECK(st.report_sequence == 2);
}

static void test_timesync_request_is_answered_on_the_report_clock(void)
{
    struct pm_emit out;
    pm_setup();

    mavlink_message_t msg;
    mavlink_msg_timesync_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                              0, 123456);
    payload_manager_handle_message(&pm, &msg, 7000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_TIMESYNC) == 1);
    const mavlink_message_t *m = emit_first(&out, MAVLINK_MSG_ID_TIMESYNC);
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    mavlink_timesync_t ts;
    mavlink_msg_timesync_decode(m, &ts);
    /* The reply mirrors the requester's ts1 into tc1 and answers from the
     * same monotonic clock the reports stamp, in the nanoseconds TIMESYNC
     * carries, so a client can age reports without a real-time clock. */
    CHECK(ts.tc1 == 123456);
    CHECK(ts.ts1 == 7000000000);
}

static void test_timesync_response_is_not_answered(void)
{
    struct pm_emit out;
    pm_setup();

    mavlink_message_t msg;
    mavlink_msg_timesync_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                              999, 123456);
    payload_manager_handle_message(&pm, &msg, 7000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_TIMESYNC) == 0);
}

static void test_request_message_is_acked_to_the_requester(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        0.0f, 0.0f, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);
    mavlink_command_ack_t ack;
    mavlink_msg_command_ack_decode(emit_first(&out, MAVLINK_MSG_ID_COMMAND_ACK), &ack);
    CHECK(ack.command == MAV_CMD_REQUEST_MESSAGE);
    CHECK(ack.result == MAV_RESULT_ACCEPTED);
    CHECK(ack.target_system == TEST_REQ_SYSTEM_ID);
    CHECK(ack.target_component == TEST_REQ_COMPONENT_ID);
}

static void test_requested_message_we_cannot_produce_is_unsupported(void)
{
    struct pm_emit out;
    pm_setup();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_ATTITUDE,
                        0.0f, 0.0f, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);
    mavlink_command_ack_t ack;
    mavlink_msg_command_ack_decode(emit_first(&out, MAVLINK_MSG_ID_COMMAND_ACK), &ack);
    CHECK(ack.result == MAV_RESULT_UNSUPPORTED);
    CHECK(out.count == 1);
}

static void test_command_for_another_component_is_ignored(void)
{
    struct pm_emit out;
    pm_setup();

    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  99, pm_config_bomb.component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  MAVLINK_MSG_ID_PAYLOAD_INFO, 0.0f, 0.0f,
                                  0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, 5000000ULL, &out);

    CHECK(out.count == 0);
}

static void test_unrelated_message_is_ignored(void)
{
    struct pm_emit out;
    pm_setup();

    mavlink_message_t msg;
    uint8_t track_uid[MAVLINK_MSG_ESAD_ARMING_FIELD_TRACK_UID_LEN] = {0};
    mavlink_msg_esad_arming_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                 0, pm_config_bomb.system_id,
                                 pm_config_bomb.component_id, 1, 0,
                                 MAVLINK_M_ESAD_REQUEST_ARM, 1, track_uid);
    payload_manager_handle_message(&pm, &msg, 5000000ULL, &out);

    CHECK(out.count == 0);
}

int main(void)
{
    test_heartbeat_keeps_generic_identity();
    test_heartbeat_custom_mode_mirrors_activation_state();
    test_wildcard_payload_info_returns_one_record_per_function();
    test_every_function_advertises_deactivate();
    test_payload_info_carries_identity_time_basis_and_labels();
    test_specific_function_selector_returns_that_record();
    test_selector_naming_nothing_returns_no_record();
    test_request_message_nan_params_read_as_zero();
    test_catalogue_status_counts_state_and_digest();
    test_request_state_returns_one_fresh_copy();
    test_state_wildcard_reports_every_function();
    test_repeated_state_request_is_fresher();
    test_timesync_request_is_answered_on_the_report_clock();
    test_timesync_response_is_not_answered();
    test_request_message_is_acked_to_the_requester();
    test_requested_message_we_cannot_produce_is_unsupported();
    test_command_for_another_component_is_ignored();
    test_unrelated_message_is_ignored();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
