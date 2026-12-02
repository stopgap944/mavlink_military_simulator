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
static struct pm_emit out;

/* Persistence shim for the board's non-volatile storage. It outlives every
 * simulated restart the way the settings partition on the board's QSPI NOR
 * outlives a power cycle: the test boots a fresh manager from what this
 * store holds, and the core writes what it wants kept back through the hook.
 */
struct fake_storage {
    uint64_t instance_epoch; /* 0 = nothing stored yet */
    unsigned int write_count;
};

static struct fake_storage store;

static bool shim_persist_instance_epoch(uint64_t epoch)
{
    store.instance_epoch = epoch;
    store.write_count++;
    return true;
}

/* A device boot, as the board does it: read the persisted epoch from
 * non-volatile storage, hand it to the core as configuration, and let the
 * core raise the instance epoch and ask the board to persist it. */
static struct pm_config active_cfg;

static void device_boot(void)
{
    active_cfg = pm_config_bomb;
    active_cfg.persisted_instance_epoch = store.instance_epoch;
    active_cfg.persist_instance_epoch = shim_persist_instance_epoch;
    payload_manager_init(&pm, &active_cfg);
}

static void inject_request_message(uint32_t message_id, uint64_t now_usec)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  (float)message_id, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, &out);
}

static uint8_t emit_count(uint32_t msgid)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid == msgid) {
            n++;
        }
    }
    return n;
}

static const mavlink_message_t *emit_first(uint32_t msgid)
{
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid == msgid) {
            return &out.msgs[i];
        }
    }
    return NULL;
}

/* Cycle 1: the first boot starts the instance epoch above every value an
 * empty storage ever held, persists it at boot — before any report leaves
 * the seam — and stamps it on the reports the Client reads. */
static void test_first_boot_starts_at_epoch_one_and_persists_it(void)
{
    memset(&store, 0, sizeof(store));
    device_boot();

    /* Written during init, before any report is emitted: the next boot —
     * power cycle included — can only move forward from here. */
    CHECK(store.instance_epoch == 1);
    CHECK(store.write_count == 1);

    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_STATE, 1000000ULL);
    CHECK(emit_count(MAVLINK_MSG_ID_PAYLOAD_STATE) == 2);
    mavlink_payload_state_t st;
    mavlink_msg_payload_state_decode(emit_first(MAVLINK_MSG_ID_PAYLOAD_STATE), &st);
    CHECK(st.instance_epoch == 1);

    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_INFO, 1100000ULL);
    mavlink_payload_info_t info;
    mavlink_msg_payload_info_decode(emit_first(MAVLINK_MSG_ID_PAYLOAD_INFO), &info);
    CHECK(info.instance_epoch == 1);
}

/* Every restart — a power cycle included, since the shimmed store outlives
 * the manager the way the settings partition outlives the device — issues an
 * instance epoch greater than every value seen before, and the reports carry
 * exactly what storage holds. */
static void test_instance_epoch_grows_monotonically_across_restarts(void)
{
    memset(&store, 0, sizeof(store));

    uint64_t highest_seen = 0;
    bool monotonic = true;
    bool reports_match_storage = true;
    for (unsigned int boot = 0; boot < 5; boot++) {
        device_boot();
        inject_request_message(MAVLINK_MSG_ID_PAYLOAD_STATE, 1000000ULL);
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(emit_first(MAVLINK_MSG_ID_PAYLOAD_STATE), &st);
        if (st.instance_epoch <= highest_seen) {
            monotonic = false;
        }
        if (store.instance_epoch != st.instance_epoch) {
            reports_match_storage = false;
        }
        highest_seen = st.instance_epoch;
    }
    CHECK(monotonic);
    CHECK(reports_match_storage);
    CHECK(highest_seen == 5);
    CHECK(store.write_count == 5);
}

int main(void)
{
    test_first_boot_starts_at_epoch_one_and_persists_it();
    test_instance_epoch_grows_monotonically_across_restarts();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
