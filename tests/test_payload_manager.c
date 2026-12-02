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

static struct payload_manager pm;

static void pm_setup(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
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

int main(void)
{
    test_heartbeat_keeps_generic_identity();
    test_heartbeat_custom_mode_mirrors_activation_state();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
