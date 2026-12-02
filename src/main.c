#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/reboot.h>
#include <stdio.h>
#include <string.h>
#include <military/mavlink.h>

#include "esad_state.h"
#include "payload_manager.h"

#define CHUNK 64
#define MAV_STACK_SIZE 2048
#define MAV_PRIORITY 5

#define ESAD_MAV_SYSTEM_ID    2
#define ESAD_MAV_COMPONENT_ID 190

#define ESAD_HEARTBEAT_INTERVAL_MS 1000
#define ESAD_TICK_TIMEOUT_MS       100

#define ESAD_ARM_LED_BLINK_HALF_PERIOD_MS 100

struct rx_block {
    void *fifo_reserved;
    size_t len;
    uint8_t data[CHUNK];
};

K_MEM_SLAB_DEFINE(rx_slab, sizeof(struct rx_block), 32, 4);
K_FIFO_DEFINE(rx_fifo);

static const struct device *const mav_uart = DEVICE_DT_GET(DT_ALIAS(mavlink_uart));
static const struct gpio_dt_spec arm_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

void uart_cb(const struct device *dev, void *user_data) {
    uart_irq_update(dev);
    while (uart_irq_rx_ready(dev)) {
        struct rx_block *block;
        if (k_mem_slab_alloc(&rx_slab, (void **)&block, K_NO_WAIT) != 0) {
            uint8_t scratch[64];
            int n = uart_fifo_read(dev, scratch, sizeof(scratch));
            if (n <= 0) break;
            continue;
        }

        block->len = uart_fifo_read(dev, block->data, CHUNK);
        if (block->len > 0) {
            k_fifo_put(&rx_fifo, block);
        } else {
            k_mem_slab_free(&rx_slab, block);
            break;
        }
    }
}

static void send_esad_state(const struct esad_sim_state *sim)
{
    mavlink_esad_state_t wire_state;
    esad_sim_fill_esad_state(sim, (uint64_t)k_uptime_get() * 1000ULL, &wire_state);

    mavlink_message_t msg;
    mavlink_msg_esad_state_pack(ESAD_MAV_SYSTEM_ID, ESAD_MAV_COMPONENT_ID, &msg,
                                wire_state.time_usec, wire_state.esad_id,
                                wire_state.arming_challenge_hash, wire_state.fault_flags,
                                wire_state.input_1, wire_state.input_2,
                                wire_state.sw_version_hash, wire_state.arming_status,
                                wire_state.munition_status, wire_state.ignition_status,
                                wire_state.munition_type, wire_state.store_id,
                                wire_state.pin_state, wire_state.arm_delay_setting,
                                wire_state.arm_delay_remaining_s, wire_state.trigger_distance_mode,
                                wire_state.track_uid);

    uint8_t buf[MAVLINK_MAX_PACKET_LEN];
    uint16_t len = mavlink_msg_to_send_buffer(buf, &msg);
    for (uint16_t i = 0; i < len; i++) {
        uart_poll_out(mav_uart, buf[i]);
    }
}

/* The board transmits what the core wants sent; it decides nothing. */
static void transmit_emit(struct pm_emit *out)
{
    uint8_t buf[MAVLINK_MAX_PACKET_LEN];
    for (uint8_t i = 0; i < out->count; i++) {
        uint16_t len = mavlink_msg_to_send_buffer(buf, &out->msgs[i]);
        for (uint16_t j = 0; j < len; j++) {
            uart_poll_out(mav_uart, buf[j]);
        }
    }
}

static void update_arm_led(const struct esad_sim_state *sim, int64_t now_ms)
{
    static int64_t last_led_toggle_ms = 0;

    if (sim->ignition_status == MAVLINK_M_ESAD_IGNITION_FIRED) {
        if ((now_ms - last_led_toggle_ms) >= ESAD_ARM_LED_BLINK_HALF_PERIOD_MS) {
            gpio_pin_toggle_dt(&arm_led);
            last_led_toggle_ms = now_ms;
        }
    } else {
        gpio_pin_set_dt(&arm_led, sim->arming_status == MAVLINK_M_ESAD_ARMING_ARMED);
    }
}

static struct payload_manager pm;

/* Key material stays in the board layer. No well-known bench key is
 * invented and no assignment mechanism is assumed: the integrator fills
 * this before turning the signing switch on. */
static uint8_t bench_secret_key[32];

/* Frame mechanics only: the parser asks the core's rule whether an
 * unsigned inbound frame may pass; the decision is the core's. */
static bool pm_accept_unsigned_cb(const mavlink_status_t *status, uint32_t msgid)
{
    ARG_UNUSED(status);
    return payload_manager_accept_unsigned(&pm, msgid);
}

/* The library's channel state is per translation unit: the core signed its
 * own emit path in payload_manager_init; this points the parsing unit at the
 * same state so inbound signatures are checked and the parser consults the
 * core's rule about unsigned frames. */
static void wire_signing(void)
{
    memcpy(pm.signing.secret_key, bench_secret_key, sizeof(pm.signing.secret_key));
    pm.signing.accept_unsigned_callback = pm_accept_unsigned_cb;
    mavlink_status_t *status = mavlink_get_channel_status(MAVLINK_COMM_0);
    status->signing = &pm.signing;
    status->signing_streams = &pm.signing_streams;
}

/* ---- Instance epoch persistence (a board concern) ----
 *
 * The core receives the epoch as configuration and asks the board to keep
 * it; this board keeps it in the settings backend on the reserved partition
 * of the quad-SPI NOR (see boards/teensy40.overlay). The FlexSPI NOR driver
 * suspends execute-in-place around every erase and program, so writing from
 * this thread is safe; the settings hooks must never run from an ISR.
 */
#if IS_ENABLED(CONFIG_SETTINGS)
#define PM_INSTANCE_EPOCH_SETTING "pm/instance_epoch"

static uint64_t board_load_instance_epoch(void)
{
    uint64_t stored = 0;
    if (settings_load_one(PM_INSTANCE_EPOCH_SETTING, &stored, sizeof(stored)) !=
        (ssize_t)sizeof(stored)) {
        return 0; /* nothing stored yet: the core starts the epochs at one */
    }
    return stored;
}

static bool board_persist_instance_epoch(uint64_t epoch)
{
    return settings_save_one(PM_INSTANCE_EPOCH_SETTING, &epoch, sizeof(epoch)) == 0;
}
#else
/* A board compiled without a settings backend keeps the epoch in RAM only,
 * so it resets every boot. The core does not care where it came from. */
static uint64_t board_load_instance_epoch(void)
{
    return 0;
}

static bool board_persist_instance_epoch(uint64_t epoch)
{
    ARG_UNUSED(epoch);
    return false;
}
#endif

/* A restart is a real device reboot by default: sys_reboot drops the USB
 * bench link, the host re-enumerates, and the log shows the gap — what an
 * integrator meets first. The PGM_RESTART_INSTANCE_ONLY option restarts the
 * device-side Instance alone instead: the instance epoch rises and the
 * installed stream rules stay, so scripted runs keep their log and their
 * rules. The Fail-safe the fault injection raises is what triggers a restart,
 * through the poll below. */
static void board_restart(void)
{
#if IS_ENABLED(CONFIG_PGM_RESTART_INSTANCE_ONLY)
    struct pm_emit emit;

    payload_manager_restart_instance(&pm, (uint64_t)k_uptime_get() * 1000ULL,
                                     &emit);
    transmit_emit(&emit);
#else
    sys_reboot(SYS_REBOOT_WARM);
#endif
}

void mav_thread(void *p1, void *p2, void *p3) {
    static mavlink_message_t msg;
    static mavlink_status_t status;
    static struct pm_config active_cfg;
    struct esad_sim_state sim;
    esad_sim_init(&sim);
#if IS_ENABLED(CONFIG_SETTINGS)
    settings_subsys_init();
    settings_load();
#endif
    /* This boot's payload table: the epoch the board read from non-volatile
     * storage, and the hook the core uses to push the raised epoch back
     * there. */
    active_cfg = pm_config_bomb;
    active_cfg.persisted_instance_epoch = board_load_instance_epoch();
    active_cfg.persist_instance_epoch = board_persist_instance_epoch;
    /* The bench knobs: which class of misbehaviour the payload produces, the
     * seed that makes a surprising run replayable, and the factor on the
     * device-truth waits. All default to the truth — no faults, and the arm
     * delay neither shortened nor lengthened. */
    active_cfg.fault_profile = CONFIG_PGM_FAULT_PROFILE;
    active_cfg.fault_seed = CONFIG_PGM_FAULT_SEED;
    active_cfg.bench_time_scale =
        (float)CONFIG_PGM_ARM_DELAY_SCALE_PERCENT / 100.0f;
    payload_manager_init(&pm, &active_cfg);
    wire_signing();

    int64_t last_heartbeat_ms = 0;
    struct pm_emit emit;

    while (1) {
        struct rx_block *blk = k_fifo_get(&rx_fifo, K_MSEC(ESAD_TICK_TIMEOUT_MS));
        bool state_changed = false;

        int64_t now_ms = k_uptime_get();
        uint64_t now_usec = (uint64_t)now_ms * 1000ULL;

        if (blk != NULL) {
            for (size_t i = 0; i < blk->len; i++) {
                if (mavlink_parse_char(MAVLINK_COMM_0, blk->data[i], &msg, &status)) {
                    if (msg.msgid == MAVLINK_MSG_ID_ESAD_ARMING) {
                        mavlink_esad_arming_t arming;
                        mavlink_msg_esad_arming_decode(&msg, &arming);
                        if (esad_sim_handle_arming_request(&sim, arming.arming_request)) {
                            state_changed = true;
                        }
                    }
                    payload_manager_handle_message(&pm, &msg, now_usec, &emit);
                    transmit_emit(&emit);
                }
            }
            k_mem_slab_free(&rx_slab, blk);
        }

        if (esad_sim_tick(&sim, now_ms)) {
            state_changed = true;
        }

        update_arm_led(&sim, now_ms);

        payload_manager_tick(&pm, now_usec, &emit);
        transmit_emit(&emit);

        /* A Fail-safe holds until the payload restarts, and rebooting is the
         * board's act rather than the core's: transmit first, so the record
         * and the state reports that say so reach the log, then perform the
         * restart this configuration selects — the real reboot, which drops
         * the bench link, or the instance-only one. */
        if (payload_manager_needs_restart(&pm)) {
            board_restart();
        }

        bool heartbeat_due = (now_ms - last_heartbeat_ms) >= ESAD_HEARTBEAT_INTERVAL_MS;
        if (heartbeat_due || state_changed) {
            send_esad_state(&sim);
            last_heartbeat_ms = now_ms;
        }
    }
}

K_THREAD_DEFINE(mav_thread_id, MAV_STACK_SIZE, mav_thread,
                NULL, NULL, NULL,
                MAV_PRIORITY, 0, 0);

int main(void) {
    gpio_pin_configure_dt(&arm_led, GPIO_OUTPUT_INACTIVE);

    while (!device_is_ready(mav_uart)) {
        k_sleep(K_MSEC(100));
    }
    uart_irq_callback_set(mav_uart, uart_cb);
    uart_irq_rx_enable(mav_uart);
    return 0;
}
