#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <stdio.h>
#include <lib/generated/include/mavlink/v2.0/military/mavlink.h>

#define CHUNK 64
#define MAV_STACK_SIZE 2048
#define MAV_PRIORITY 5

struct rx_block {
    void *fifo_reserved;
    size_t len;
    uint8_t data[CHUNK];
};

K_MEM_SLAB_DEFINE(rx_slab, sizeof(struct rx_block), 32, 4);
K_FIFO_DEFINE(rx_fifo);

static const struct device *const mav_uart = DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart0));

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

void mav_thread(void *p1, void *p2, void *p3) {
    static mavlink_message_t msg;
    static mavlink_status_t status;

    while (1) {
        struct rx_block *blk = k_fifo_get(&rx_fifo, K_FOREVER);

        for (size_t i = 0; i < blk->len; i++) {
            if (mavlink_parse_char(MAVLINK_COMM_0, blk->data[i], &msg, &status)) {
                if (msg.msgid == MAVLINK_MSG_ID_RC_CHANNELS) {
                    mavlink_rc_channels_t rc;
                    mavlink_msg_rc_channels_decode(&msg, &rc);

                    bool ch8_low  = rc.chan8_raw < 1100;
                    bool ch8_high = rc.chan8_raw > 1900;
                    bool ch9_low  = rc.chan9_raw < 1100;
                    bool ch9_high = rc.chan9_raw > 1900;

                    const char *state;
                    if (!ch8_low && !ch8_high) {
                        state = "PLD: ERROR\r";
                    } else if (!ch9_low && !ch9_high) {
                        state = "PLD: ERROR\r";
                    } else if (ch8_low  && ch9_low)  {
                        state = "PLD: READY\r";
                    } else if (ch8_high && ch9_low)  {
                        state = "PLD: ARMED\r";
                    } else if (ch8_high && ch9_high) {
                        state = "PLD: EXECUTE\r";
                    } else {
                        state = "PLD: ERROR\r";
                    }

                    for (const char *p = state; *p; p++) uart_poll_out(mav_uart, *p);
                }
            }
        }

        k_mem_slab_free(&rx_slab, blk);
    }
}

K_THREAD_DEFINE(mav_thread_id, MAV_STACK_SIZE, mav_thread,
                NULL, NULL, NULL,
                MAV_PRIORITY, 0, 0);

int main(void) {
    while (!device_is_ready(mav_uart)) {
        k_sleep(K_MSEC(100));
    }
    uart_irq_callback_set(mav_uart, uart_cb);
    uart_irq_rx_enable(mav_uart);
    return 0;
}
