#ifndef PGM_TRANSPORT_H
#define PGM_TRANSPORT_H

/* The transport seam between the wire and the composition root (ADR-0008).
 *
 * Exactly one transport is compiled into a build, chosen by the
 * PGM_TRANSPORT Kconfig choice beside the payload-variant knobs: UART or
 * USB CDC-ACM — both behind the board's mavlink-uart devicetree alias —
 * or UDP Ethernet on the Teensy 4.1 (transport_eth.c). The Payload
 * Manager core never sees bytes; this module and main.c are the whole
 * byte plumbing.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The block size the serial receive path queues with; the Ethernet one
 * queues a whole datagram, up to MAVLINK_MAX_PACKET_LEN. */
#define TRANSPORT_CHUNK 64

/* Wait for the link device and arm reception. Returns once the wire can
 * carry bytes; a device that never comes up is broken hardware, not a
 * runtime link state. */
void transport_open(void);

/* Wait up to timeout_ms for inbound bytes to be ready to read. The wait is
 * the application's tick clock, so the timeout stays the caller's. */
void transport_poll(int32_t timeout_ms);

/* Copy out the bytes that arrived, up to len of them, and return how many
 * (0 when nothing is waiting). One call drains one queued block.
 * shortcut: a buffer under the queued block drops the rest of it; upgrade
 * to a position cursor when a caller passes one. */
size_t transport_read(uint8_t *buf, size_t len);

/* Push bytes onto the wire. On CDC-ACM a link with no host holding the
 * port drops the write rather than queueing it for the next opener — the
 * quiet open of issue #38. */
void transport_write(const uint8_t *buf, size_t len);

/* Whether a Client can be talking to us, from hardware only (ADR-0008):
 * the host data-terminal signal (DTR) on CDC, the PHY carrier on
 * Ethernet, always present on a driver with no line state to report —
 * the Nucleo precedent. No synthetic timeouts or heartbeats. */
bool transport_link_present(void);

#endif /* PGM_TRANSPORT_H */
