#pragma once

/* Payload Manager core: the single protocol seam.
 *
 * The core owns every protocol decision. It takes configuration (the payload
 * table) and a caller-supplied monotonic clock value in, takes inbound MAVLink
 * messages in, and collects the MAVLink messages it wants to send into an emit
 * set for the caller to pack onto the bench link. It does no IO, no printing
 * and no clock reading of its own, so it host-compiles with nothing but the
 * dialect headers and the C standard library.
 *
 * The board layer (src/main.c) owns the serial device, the led, the periodic
 * poll, reboot and storage; it hands inbound messages here and transmits what
 * comes back out, deciding nothing.
 */

#include <stdbool.h>
#include <stdint.h>

#include <military/mavlink.h>

#define PM_MAX_FUNCTIONS 4
#define PM_MAX_EMIT 8
#define PM_HEARTBEAT_INTERVAL_USEC 1000000ULL

/* One Function of a payload: numeric identity, meaning, how it activates,
 * what it accepts, its display label and how long its reports stay valid. */
struct pm_function_config {
    uint16_t function_id;
    uint16_t function_type;     /* PAYLOAD_FUNCTION_TYPE */
    uint8_t activation_pattern; /* PAYLOAD_ACTIVATION_PATTERN */
    uint32_t capability_flags;  /* PAYLOAD_CAPABILITY_FLAGS bitmask */
    uint32_t valid_for_msec;
    const char *function_label;
};

/* One Payload presented by this manager: its identity, its Functions, and
 * the payload-level resource pool the resource ticket accounts against. */
struct pm_config {
    uint8_t system_id;
    uint8_t component_id;
    uint16_t payload_id;
    uint8_t payload_category; /* PAYLOAD_CATEGORY */
    const char *payload_label;
    uint16_t resource_id;      /* pool identity; payload-scoped, not per Function */
    uint32_t resource_capacity;
    uint8_t function_count;
    struct pm_function_config functions[PM_MAX_FUNCTIONS];
    /* The one signing switch, off by default: the device speaks unsigned.
     * Enabling it signs outbound dialect traffic and ties the rule that
     * drops unsigned inbound frames (see payload_manager_accept_unsigned),
     * so the two can never disagree and strand the bench link. */
    bool signing_enabled;
};

/* The bomb: payload id 11, two vendor-defined single-use Functions —
 * command-detonate and proximity — sharing a one-unit resource pool. */
extern const struct pm_config pm_config_bomb;

/* Outbound messages the core wants sent, collected for the caller. Entry
 * points reset the set, then append; the caller drains msgs[0..count) after
 * each call and transmits them in order. */
struct pm_emit {
    mavlink_message_t msgs[PM_MAX_EMIT];
    uint8_t count;
};

struct pm_function_state {
    uint8_t activation_state; /* PAYLOAD_ACTIVATION_STATE ladder position */
    uint32_t report_sequence; /* rises with every state report for this Function */
};

struct payload_manager {
    const struct pm_config *cfg;
    /* Signing state the board exposes to the MAVLink channel
     * (mavlink_get_channel_status(..)->signing / ->signing_streams); the
     * board fills secret_key, the core decides everything else. */
    mavlink_signing_t signing;
    mavlink_signing_streams_t signing_streams;
    uint64_t last_heartbeat_usec;
    uint32_t catalogue_report_sequence;
    struct pm_function_state functions[PM_MAX_FUNCTIONS];
};

/* Starts the manager against a configuration. Emits nothing yet; startup,
 * change and renewal reports arrive with the renewal ticket. */
void payload_manager_init(struct payload_manager *pm, const struct pm_config *cfg);

/* Periodic duty, called by the board at its poll rate with the monotonic
 * clock in microseconds. Heartbeat is the tracer's only periodic emit. */
void payload_manager_tick(struct payload_manager *pm, uint64_t now_usec,
                          struct pm_emit *out);

/* One inbound MAVLink message from the bench link. The core answers what it
 * knows (REQUEST_MESSAGE report pulls, TIMESYNC) into out and ignores the
 * rest, including the ESAD-specific messages the board still consumes.
 * With the signing switch on, an unsigned frame other than SETUP_SIGNING is
 * dropped here without an answer, per the dialect's signing rule. */
void payload_manager_handle_message(struct payload_manager *pm,
                                    const mavlink_message_t *msg,
                                    uint64_t now_usec, struct pm_emit *out);

/* The inbound acceptance rule for UNSIGNED frames, one source for the same
 * decision handle_message enforces and the board's parser consults through
 * mavlink_signing_t's accept_unsigned_callback: while the signing switch is
 * off every unsigned frame is accepted (the bench produces nothing else),
 * while it is on only SETUP_SIGNING is. Not a second seam — a query on this
 * one, reachable from the host test like everything else.
 *
 * Timestamp policy, recorded as a decision: the signing timestamp is fed
 * from the same instance-monotonic microsecond clock the reports stamp
 * (now_usec of tick / handle_message), so there is one time source. The
 * library's new-stream freshness check is
 * `inbound + 60 * 100000 < local`, so on microsecond ticks the window is 6
 * seconds, not the minute its comment claims — and a device counter starting
 * near zero against a wall-clock peer is rejected outright (the stream never
 * establishes) with the visible reason OLD_TIMESTAMP, never silently. */
bool payload_manager_accept_unsigned(const struct payload_manager *pm,
                                     uint32_t msgid);
