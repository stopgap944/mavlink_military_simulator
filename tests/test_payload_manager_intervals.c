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

int main(void)
{
    test_installed_interval_streams_one_function_on_the_tick();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
