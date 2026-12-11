/* The serial transport: the board's mavlink-uart device — CDC-ACM on the
 * Teensies, a real USART on the Nucleo — carrying bytes and a link-present
 * signal for the composition root (transport.h, ADR-0008).
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <string.h>

#include "transport.h"

static const struct device *const mav_uart =
    DEVICE_DT_GET(DT_ALIAS(mavlink_uart));

struct rx_block {
    void *fifo_reserved;
    size_t len;
    uint8_t data[TRANSPORT_CHUNK];
};

/* The rx queue depth: 32 covers a Teensy's USB backlog; the Nucleo-F103RB
 * passes -DPGM_RX_SLAB_BLOCKS=8 to fit its 20 KB of RAM (see the
 * application CMakeLists). Overflow of the full queue is already handled
 * in uart_isr by draining to a scratch buffer. */
#ifndef PGM_RX_SLAB_BLOCKS
#define PGM_RX_SLAB_BLOCKS 32
#endif
K_MEM_SLAB_DEFINE(rx_slab, sizeof(struct rx_block), PGM_RX_SLAB_BLOCKS, 4);
K_FIFO_DEFINE(rx_fifo);

void uart_isr(const struct device *dev, void *user_data) {
    uart_irq_update(dev);
    while (uart_irq_rx_ready(dev)) {
        struct rx_block *block;
        if (k_mem_slab_alloc(&rx_slab, (void **)&block, K_NO_WAIT) != 0) {
            uint8_t scratch[64];
            int n = uart_fifo_read(dev, scratch, sizeof(scratch));
            if (n <= 0) break;
            continue;
        }

        block->len = uart_fifo_read(dev, block->data, TRANSPORT_CHUNK);
        if (block->len > 0) {
            k_fifo_put(&rx_fifo, block);
        } else {
            k_mem_slab_free(&rx_slab, block);
            break;
        }
    }
}

/* The block the ISR queued that the application has not read out yet. */
static struct rx_block *pending;

void transport_open(void)
{
    while (!device_is_ready(mav_uart)) {
        k_sleep(K_MSEC(100));
    }
    uart_irq_callback_set(mav_uart, uart_isr);
    uart_irq_rx_enable(mav_uart);
}

void transport_poll(int32_t timeout_ms)
{
    if (pending == NULL) {
        pending = k_fifo_get(&rx_fifo, K_MSEC(timeout_ms));
    }
}

size_t transport_read(uint8_t *buf, size_t len)
{
    if (pending == NULL) {
        return 0;
    }

    size_t n = MIN(len, pending->len);
    memcpy(buf, pending->data, n);
    k_mem_slab_free(&rx_slab, pending);
    pending = NULL;
    return n;
}

/* The CDC-ACM driver queues writes whether or not a host holds the port,
 * so everything emitted while the link was down waits in the TX ring and
 * reaches the next opener starting mid-frame: the torn backlog of issue
 * #38, whose bytes the Client records as unread on every open. With no
 * reader there is nothing to queue for, so the write is dropped instead —
 * the link-loss record already says the link was down, and a Client
 * arriving after boot pulls the catalogue itself; bytes already in the ring
 * when the host lets go still greet the next opener. A driver with no line
 * state to report (the Nucleo's real UART) is written to as before.
 *
 * TX capacity is accounted for at the board layer: the CDC nodes set
 * hw-flow-control, which makes the driver's poll_out wait for room in its
 * ring instead of silently discarding at ring-full — the truncation of
 * issue #56, where one tick's flush of a full FTP burst (one ACK plus five
 * 262-byte frames, 1572 bytes) overran the 1 KiB ring, which the host
 * drains at only ~64 B/ms while the flush runs, so only the first ~1.2 kB
 * reached the host.
 * A real UART needs no such accounting: its poll_out blocks while the
 * hardware FIFO drains at the baud rate, so a burst costs tick time (1572
 * bytes at 115200 is ~136 ms) and never costs bytes. */
void transport_write(const uint8_t *buf, size_t len)
{
    uint32_t dtr = 0;

    if (uart_line_ctrl_get(mav_uart, UART_LINE_CTRL_DTR, &dtr) == 0 &&
        dtr == 0) {
        return;
    }

    for (size_t i = 0; i < len; i++) {
        uart_poll_out(mav_uart, buf[i]);
    }
}

/* On a USB CDC-ACM serial link — the mav link on both Teensies — the
 * device side cannot see the cable; what it can see is the host
 * data-terminal signal. DTR is set while the host holds the virtual port
 * open and drops when the host closes it and on USB reset and disconnect,
 * which is the honest form of "no Client can be talking to us". A driver
 * with no line state to report (the Nucleo's real UART) is always present
 * rather than invented as absent. */
bool transport_link_present(void)
{
    uint32_t dtr = 0;

    if (uart_line_ctrl_get(mav_uart, UART_LINE_CTRL_DTR, &dtr) != 0) {
        return true;
    }
    return dtr != 0;
}
