/* Bench transport-level fault injection (issue #73).
 *
 * The protocol faults (PGM_FAULT_PROFILE and friends) make the payload
 * misbehave on the wire; these make the link itself misbehave. The
 * composition root injects them at the transport seam, so the Payload
 * Manager core stays byte-free and one site covers every transport:
 *
 * - a link that flaps: the link observation goes false for the first
 *   PGM_LINK_FLAP_DOWN_MS of every PGM_LINK_FLAP_PERIOD_MS of uptime and
 *   back for the rest of it, so the existing link-loss Inhibit record
 *   fires and recovers on a schedule the run replays;
 * - junk mid-stream rather than only at open (the #38 finding
 *   generalized): fixed junk bytes stamped over the middle of a received
 *   block once per period, tearing a frame in progress so the firmware
 *   parser must resync. Junk injects toward the device only; the Client
 *   already meets junk at open.
 *
 * Deterministic by construction — uptime drives the schedules and the
 * junk is a fixed pattern — so the same knob values with the same traffic
 * replay the same run. The knobs exist only inside CONFIG_PGM_BENCH_PROFILE
 * and each compiles out at 0, so a bench build that says nothing here is
 * byte-identical to a build without this file.
 */

#ifndef PGM_TRANSPORT_FAULT_H
#define PGM_TRANSPORT_FAULT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The splice width; a block shorter than twice it passes whole. */
#define PGM_FAULT_JUNK_LEN 4

/* Whether the flap schedule reports the link up at now_ms: away for the
 * first down_ms of every period_ms, so both edges land on ordinary ticks.
 * A down_ms at or beyond the period_ms never lets the link back. The
 * caller keeps the hardware signal in charge: it ANDs this with the real
 * presence, so a Client that actually let go stays down. */
static inline bool transport_fault_flap_present(int64_t now_ms, int32_t period_ms,
                                                int32_t down_ms)
{
    return (now_ms % period_ms) >= down_ms;
}

/* Stamp the junk over the middle of a just-received block, once per
 * period_ms: every period with bytes to tear gets exactly one splice, and
 * the first read splices right away. */
static inline void transport_fault_junk_inject(uint8_t *chunk, size_t n,
                                               int64_t now_ms, int32_t period_ms)
{
    static const uint8_t junk[PGM_FAULT_JUNK_LEN] = { 0xDE, 0xAD, 0xBE, 0xEF };
    static int64_t last_period = -1;
    int64_t period = now_ms / period_ms;

    if (period == last_period || n < 2 * PGM_FAULT_JUNK_LEN) {
        return;
    }
    last_period = period;
    memcpy(chunk + n / 2, junk, PGM_FAULT_JUNK_LEN);
}

#endif /* PGM_TRANSPORT_FAULT_H */
