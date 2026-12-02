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
#define PM_MAX_STREAM_RULES 8
/* Recent operation requests held for duplicate suppression and to answer a
 * cancellation from the recorded outcome. A single client on the bench link
 * does not outrun this; the slot is reused round-robin once it wraps. */
#define PM_MAX_OPERATION_RECORDS 4
#define PM_HEARTBEAT_INTERVAL_USEC 1000000ULL

/* The reports a client can install a stream rule for, in the order
 * pm_config.default_interval_usec is filled in. PAYLOAD_OPERATION_* messages
 * are neither queried nor streamed, so they are absent. */
enum pm_stream_kind {
    PM_STREAM_INFO,
    PM_STREAM_STATE,
    PM_STREAM_RESOURCE,
    PM_STREAM_INHIBIT,
    PM_STREAM_MEASUREMENT,
    PM_STREAM_CATALOGUE_STATUS,
    PM_STREAM_KIND_COUNT
};

/* One installed stream rule. The message id together with the full selector
 * tuple identifies it, so two different tuples are two rules and the same
 * tuple replaces what it found. A selector of 0 is a wildcard at that level;
 * record_selector is resource_id, inhibit_id or measurement_id, whichever the
 * message names. interval_usec of 0 means the payload type's own default for
 * that report: unsolicited today, a data change otherwise. */
struct pm_stream_rule {
    bool in_use;
    uint32_t message_id;
    uint16_t payload_selector;
    uint16_t function_selector;
    uint16_t record_selector;
    uint32_t interval_usec;
    uint64_t last_emitted_usec;
};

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

/* The board's offer of non-volatile storage: the core computes the next
 * instance epoch and asks the board to keep it through this hook. The core
 * carries no storage dependency of its own — the board binds the hook to its
 * settings backend, and the host test drives it with a shim that outlives
 * simulated restarts. Returns true when the value was stored. */
typedef bool (*pm_persist_epoch_fn)(uint64_t epoch);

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
    /* The interval an interval of 0 restores, per report type. All zero is
     * the unsolicited default: startup, change and renewal only, so giving a
     * payload type a default stream is a data change here. */
    uint32_t default_interval_usec[PM_STREAM_KIND_COUNT];
    /* The one signing switch, off by default: the device speaks unsigned.
     * Enabling it signs outbound dialect traffic and ties the rule that
     * drops unsigned inbound frames (see payload_manager_accept_unsigned),
     * so the two can never disagree and strand the bench link. */
    bool signing_enabled;
    /* The highest instance epoch the board has read from or written to
     * non-volatile storage. Zero means storage holds nothing yet, so the
     * first instance epoch the core issues is one. The core only ever raises
     * the epoch from this value and hands the new value back through
     * persist_instance_epoch, so every epoch is greater than every value seen
     * before across restarts — power cycles included. The board owns storage;
     * the core never reads or writes it directly. */
    uint64_t persisted_instance_epoch;
    pm_persist_epoch_fn persist_instance_epoch;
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

/* One processed operation request, kept so a resend on the same requester,
 * session and request key is answered as a duplicate rather than re-run, and
 * so a cancellation can be answered from the recorded outcome. The correlation
 * fields are copied from the request so any answer echoes them back. */
struct pm_operation_record {
    bool used;
    uint8_t requester_system_id;   /* duplicate key: requester, session, request */
    uint8_t requester_component_id;
    uint32_t session_id;
    uint32_t request_id;
    uint8_t operation;             /* PAYLOAD_OPERATION, echoed in the status */
    uint16_t payload_id;
    uint16_t function_id;
    uint16_t profile_version;
    uint16_t action_id;
    uint16_t property_id;
    uint16_t binding_id;
    uint64_t requested_instance_epoch;
    uint32_t descriptor_revision;
    uint8_t stage;                 /* PAYLOAD_OPERATION_STAGE, the recorded outcome */
    uint16_t result;               /* PAYLOAD_OPERATION_RESULT, the recorded outcome */
};

struct payload_manager {
    const struct pm_config *cfg;
    /* The epoch this Instance reports under: raised from the persisted value
     * at init, and again on an instance-only restart, then handed to the
     * board to persist. The manager epoch is the device boot's snapshot of
     * it: a real device reboot re-initialises and raises it, an instance-only
     * restart leaves it alone, which is how the Client can tell its installed
     * stream rules survived. Reported in PAYLOAD_CATALOGUE_STATUS. */
    uint64_t instance_epoch;
    uint64_t manager_epoch;
    /* Signing state the board exposes to the MAVLink channel
     * (mavlink_get_channel_status(..)->signing / ->signing_streams); the
     * board fills secret_key, the core decides everything else. */
    mavlink_signing_t signing;
    mavlink_signing_streams_t signing_streams;
    uint64_t last_heartbeat_usec;
    uint32_t catalogue_report_sequence;
    uint16_t selected_function_id; /* which Function the operator input drives */
    uint8_t next_operation_record;
    struct pm_operation_record operation_records[PM_MAX_OPERATION_RECORDS];
    struct pm_function_state functions[PM_MAX_FUNCTIONS];
    /* Stream rules installed with MAV_CMD_SET_MESSAGE_INTERVAL, inspected on
     * every tick so a rule change takes effect without a restart. */
    struct pm_stream_rule rules[PM_MAX_STREAM_RULES];
};

/* Starts the manager against a configuration. Emits nothing yet; startup,
 * change and renewal reports arrive with the renewal ticket. */
void payload_manager_init(struct payload_manager *pm, const struct pm_config *cfg);

/* Restart the device-side Instance only — the cheap mode the configuration
 * option selects for scripted runs. The instance epoch rises (and the board
 * is asked to persist it), the Functions boot disarmed, and the operation
 * records are forgotten; the installed stream rules and the manager epoch
 * stay, so a Client that reads PAYLOAD_CATALOGUE_STATUS sees the same manager
 * epoch and keeps its schedule. A real device reboot is instead the board
 * calling payload_manager_init again: every rule is gone and the manager
 * epoch has moved on. Emits nothing itself; startup reports arrive with the
 * renewal duty. */
void payload_manager_restart_instance(struct payload_manager *pm,
                                      uint64_t now_usec, struct pm_emit *out);

/* Periodic duty, called by the board at its poll rate with the monotonic
 * clock in microseconds. Emits the heartbeat and every report due under an
 * installed stream rule.
 *
 * Heartbeat mirror rule (contract): HEARTBEAT.custom_mode mirrors activation
 * state as a convenience for a generic ground station, never an authority.
 * Each Function reports its own ladder position in its own PAYLOAD_STATE; the
 * single heartbeat cannot show two Functions at once, so where they differ
 * custom_mode carries the most advanced activation state across them. A client
 * that needs per-Function state reads PAYLOAD_STATE, not the heartbeat. */
void payload_manager_tick(struct payload_manager *pm, uint64_t now_usec,
                          struct pm_emit *out);

/* Moves which Function an operator input drives. This is a local act on the
 * device: it changes no Function's arming and emits nothing at all, which is
 * why changing the selected Mode can never arm or disarm anything. */
void payload_manager_select_function(struct payload_manager *pm,
                                     uint16_t function_id, struct pm_emit *out);

/* One inbound MAVLink message from the bench link. The core answers what it
 * knows (REQUEST_MESSAGE report pulls, SET_MESSAGE_INTERVAL rule changes,
 * TIMESYNC, PAYLOAD_OPERATION_REQUEST and PAYLOAD_OPERATION_CANCEL) into out,
 * answers a command it cannot carry or does not know with the matching
 * COMMAND_ACK result, and ignores the rest, including the ESAD-specific
 * messages the board still consumes. An operation request is answered with
 * PAYLOAD_OPERATION_STATUS, never with a COMMAND_ACK. With the signing switch
 * on, an unsigned frame other than SETUP_SIGNING is dropped here without an
 * answer, per the dialect's signing rule. */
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
