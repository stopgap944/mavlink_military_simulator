#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/gpio.h>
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

void mav_thread(void *p1, void *p2, void *p3) {
    static mavlink_message_t msg;
    static mavlink_status_t status;
    struct esad_sim_state sim;
    esad_sim_init(&sim);
    payload_manager_init(&pm, &pm_config_bomb);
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
