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

/* ---- The bench persona (ADR-0009): one compile-time switch ----
 *
 * The bench apparatus — the fault profile and seed, the bench time scale
 * and the injected-fault Inhibit record — is compiled in only when the
 * build defines CONFIG_PGM_BENCH_PROFILE: the Kconfig switch of a Zephyr
 * build, defined by hand in the host test build (see tests/CMakeLists.txt).
 * A build that says nothing is the modeling persona, the hardware-matrix
 * target: the apparatus is dead-stripped from the image, not merely idle
 * in it, which is what lets the smallest chips hold the firmware. The
 * Teensy 4.0 and 4.1 board configs keep the bench-persona build the client
 * simulator's evidence flow runs on. */
#ifdef CONFIG_PGM_BENCH_PROFILE
#define PGM_BENCH 1
#else
#define PGM_BENCH 0
#endif

#define PM_MAX_FUNCTIONS 4
/* 8 covered one report per Function plus an answer; payload-level inhibit
 * records are filed under every Function that advertises the inhibit
 * capability, so a change and a due rule can land more copies on one tick;
 * an Activation with a configured duration can now put a grant ACCEPTED at
 * the request and an EXECUTING or COMPLETED status on a later tick, so a
 * completion tick can carry a status, a change-driven state report, every
 * inhibit copy the payload opens, the renewal duty for every Function and
 * the scheduled rule reports for one tick on top. A capacity, not a
 * contract: a bigger table can raise it further, and a small-RAM board
 * lowers it at compile time (-DPM_MAX_EMIT, see the application
 * CMakeLists); overflow drops the emit, and the renewal duty or stream
 * rule owes it again on schedule — a dropped renewal retries at the next
 * renewal interval, at most half a validity period. */
#ifndef PM_MAX_EMIT
#define PM_MAX_EMIT 24
#endif
#define PM_MAX_STREAM_RULES 8
/* Recent operation requests held so that a repeat under the recorded key is
 * answered from the record — the recorded final stage and result of a finished
 * request, the current stage of one still running — rather than a flat
 * duplicate pair, and to answer a cancellation from the recorded outcome.
 * Sized to hold every outcome a single resending link on the bench can have
 * outstanding and recently finished at once, so a resend sent to recover a
 * lost final status still finds its outcome; the slot is reused round-robin
 * once it wraps and the overwritten key moves to the released-key store. A
 * capacity, not a protocol contract (Repeated Requests and Records), and a
 * small-RAM board lowers it at compile time (-DPM_MAX_OPERATION_RECORDS,
 * see the application CMakeLists). */
#ifndef PM_MAX_OPERATION_RECORDS
#define PM_MAX_OPERATION_RECORDS 16
#endif
/* Keys whose record the round-robin store has overwritten to make room. The
 * key is still recognised, so a repeat under it is not run as a new request,
 * but its outcome is no longer held and the repeat answers UNKNOWN +
 * DUPLICATE. A bounded approximation of the spec's separate outcome store for
 * a full record set; a capacity, not contract. */
#define PM_MAX_RELEASED_KEYS 8
#define PM_HEARTBEAT_INTERVAL_USEC 1000000ULL
/* The payload catalogue document served over read-only File Transfer: one
 * document per build row, generated into this buffer from the row at init,
 * and the general metadata file COMPONENT_METADATA points at into the
 * smaller one. Sized for the three shipped rows with headroom; issue #36's
 * per-Function profile listing moved it from 768. shortcut: the generator
 * truncates at the buffer end rather than overflowing; a fourth bound
 * profile or longer labels raise PM_CATALOGUE_BYTES. */
#define PM_CATALOGUE_BYTES 1536
#define PM_METADATA_BYTES 256
/* The events metadata document the general file lists for
 * COMP_METADATA_TYPE_EVENTS, generated from the same row: its minimum form
 * — the bound events with their composed wire ids and the identity
 * arguments. shortcut: 512 bytes covers three bound events with headroom;
 * a row binding more or naming them longer raises PM_EVENTS_BYTES. */
#define PM_EVENTS_BYTES 512
/* The Events interface's retransmit buffer: "Keep a buffer of the most
 * recently sent events, so that they can be re-sent if requested" (Sending
 * Events). shortcut: the last 8 events are held, upgrade when a Client's
 * recovery window can span more than 8 bound events — the rows fire on run
 * completions and fault raise/clear, far slower than any such window.
 * A small-RAM board lowers it at compile time (-DPM_EVENT_RING, see the
 * application CMakeLists). */
#ifndef PM_EVENT_RING
#define PM_EVENT_RING 8
#endif
/* The Events interface's regular broadcast of the latest sequence number,
 * "nominally every 3 seconds" (Sending Events), so a receiver detects lost
 * events even while no new event is sent. */
#define PM_EVENT_SEQUENCE_INTERVAL_USEC 3000000ULL
/* The gcs_secondary list a development.xml CONTROL_STATUS carries is ten
 * system ids; the manager keeps that whole list to decide who may request. */
#define PM_CONTROL_STATUS_SECONDARY 10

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

/* Which class of misbehaviour the simulated payload produces, selectable per
 * payload type. OFF is the default, so a table that says nothing about faults
 * behaves the way it did before faults existed.
 *
 * SELF_CLEARING: every fault expires on its own timer and the payload returns
 * to service without being touched. FAIL_SAFE: every fault is a Fail-safe,
 * which holds until the payload is restarted and refuses operations while it
 * holds. BOTH_IN_ONE_LOG: the first fault clears itself and the next one is a
 * Fail-safe, so a bench run can watch a Client recover from one and fail
 * again inside a single log. */
enum pm_fault_profile {
    PM_FAULT_PROFILE_OFF = 0,
    PM_FAULT_PROFILE_SELF_CLEARING,
    PM_FAULT_PROFILE_FAIL_SAFE,
    PM_FAULT_PROFILE_BOTH_IN_ONE_LOG
};

/* The inhibit records this manager reports, identified by stable inhibit_id
 * values that the interface contract names (ticket 14) because the catalogue
 * that would otherwise define them is deliberately absent. The safe
 * separation timer is the window after a store is separated during which
 * arming is not yet permitted; link loss is the bench link being down. */
#define PM_INHIBIT_ID_SAFE_SEPARATION_TIMER 1
#define PM_INHIBIT_ID_LINK_LOSS 2
/* The fault the seeded timer raises: reason HEALTH, no linked measurement.
 * Raised together with the health and availability axes, never on its own. */
#define PM_INHIBIT_ID_FAULT 3
/* One entry per inhibit record: the record's state lives in the manager
 * under this index, and the descriptor table in payload_manager.c names the
 * same row with its contract id and reason. A fourth record is one entry
 * here and one descriptor row. */
enum pm_inhibit_index {
    PM_INHIBIT_SAFE_SEPARATION,
    PM_INHIBIT_LINK_LOSS,
#if PGM_BENCH
    PM_INHIBIT_FAULT,
#endif
    PM_INHIBIT_COUNT
};
/* The countdown the safe separation timer links: remaining time in seconds,
 * kind PAYLOAD_MEASUREMENT_KIND_DURATION_REMAINING_S, role
 * PAYLOAD_INHIBIT_MEASUREMENT_ROLE_REMAINING_UNTIL_CLEAR. A contract-named
 * identifier, as the inhibit ids are; a value of 0 grants nothing. */
#define PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING 1

/* How a Client addresses one report: the message id together with the full
 * selector tuple, the key the contract gives the Stream rule table. A
 * selector of 0 is a wildcard at that level; record_selector is resource_id,
 * inhibit_id or measurement_id, whichever the message names. The same tuple
 * names one rule and one one-shot pull alike, so the lookup, the interval
 * command and the installed rule all carry this one type. */
struct pm_selector_tuple {
    uint32_t message_id;
    uint16_t payload_selector;
    uint16_t function_selector;
    uint16_t record_selector;
};

/* One installed stream rule. The selector tuple identifies it, so two
 * different tuples are two rules and the same tuple replaces what it found.
 * interval_usec of 0 means the payload type's own default for that report:
 * unsolicited today, a data change otherwise. */
struct pm_stream_rule {
    bool in_use;
    struct pm_selector_tuple sel;
    uint32_t interval_usec;
    uint64_t last_emitted_usec;
    /* Set when capacity falls: whole rules are suspended, never partial
     * records, and a suspended rule emits nothing and schedules nothing
     * until its whole reservation fits again (Querying and Streaming
     * Reports). */
    bool suspended;
    /* Rises with every install and every replace, so when capacity falls the
     * most recently installed rule of equal breadth is the one suspended
     * first ("the most recently installed first among equals"). */
    uint64_t install_seq;
};

/* One action or property of the capability profile bound to a Function
 * (issue #36), as the catalogue document lists it and as steps 10 to 12 of
 * § Processing Order resolve a PROFILE request against it. The binding ids
 * are the payload-operation bindings the wire names: an action carries its
 * request-role binding in binding_id; an integer property carries its read
 * role in binding_id and its write role in write_binding_id; a read-only
 * string property carries its read role alone, and its value is row data.
 * An event bound through the profile (issue #33) carries its 24-bit
 * eventId in id and its report-role binding in binding_id; the 32-bit wire
 * id composes that eventId with the eventScope, which is the sending
 * component's MAVLink component id (§ Event Bindings). */
enum pm_profile_item {
    PM_PROFILE_ITEM_ACTION,   /* actionId; lifecycle_effect moves the ladder */
    PM_PROFILE_ITEM_INT_READ_WRITE, /* propertyId of the writable integer   */
    PM_PROFILE_ITEM_STR_READ,       /* propertyId of the read-only string    */
    PM_PROFILE_ITEM_EVENT,          /* eventId; the wire id composes the
                                     * eventScope with it (issue #33) */
};

struct pm_profile_entry {
    uint16_t id;        /* actionId / propertyId / eventId within the profile */
    uint16_t binding_id;       /* request-role or read-role binding */
    uint16_t write_binding_id; /* INT_READ_WRITE's write-role binding, else 0 */
    uint8_t item;              /* enum pm_profile_item */
    /* ACTION: the generic PAYLOAD_OPERATION whose effect the action mirrors
     * (§ Stops, § Lifecycle Preconditions: an action is reported exactly as
     * that operation would be), 0 for an effect of none. */
    uint8_t lifecycle_effect;
    int32_t minimum;           /* INT_READ_WRITE: inclusive value bounds */
    int32_t maximum;
    int32_t initial;           /* the value each Instance boots the property with */
    const char *string_value;  /* STR_READ: the row-held value, reported on read */
};

/* One Function of a payload: numeric identity, meaning, how it activates,
 * what it accepts, its display label and how long its reports stay valid. */
struct pm_function_config {
    uint16_t function_id;
    uint16_t function_type;     /* PAYLOAD_FUNCTION_TYPE */
    uint8_t activation_pattern; /* PAYLOAD_ACTIVATION_PATTERN */
    uint32_t capability_flags;  /* PAYLOAD_CAPABILITY_FLAGS bitmask */
    /* How long this Function's reports stay current, in ms. 0 is read as 1,
     * the smallest value the report field allows, so a row that never heard
     * of the field still reports current. */
    uint32_t valid_for_msec;
    const char *function_label;
    /* The reverse-domain key that names a PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED
     * type (ICD §4); NULL for a Function of a standard type, which needs no
     * key. The served catalogue carries it when present. */
    const char *private_type_key;
    /* The capability profile bound to this Function (issue #36), exactly as
     * the catalogue document lists it (§14): "A function exposes only the
     * profiles its catalogue entry names", and the entries a PROFILE request
     * resolves against are these rows. NULL declares no profile bound: every
     * PROFILE request then answers UNKNOWN_ACTION at step 11 — resolved,
     * not blanket-refused — while generic operations are untouched. */
    const char *profile_id;
    uint16_t profile_version;
    const struct pm_profile_entry *profile_entries;
    uint8_t profile_entry_count;
    /* Units an Activation of this Function spends from the payload's one
     * pool: one for a Mode with no burst, a burst for a full-auto Mode. 0 is
     * read as 1, so a Function that never heard of the field spends one. */
    uint32_t burst_size;
    /* The interval an accepted Activation of this Function occupies. The
     * bench factor on the payload row (pm_config.bench_time_scale) compresses
     * it the same way it compresses the Safe separation timer, so a capture
     * runs at full speed or compressed and a new Payload row sets its own
     * timing. 0 preserves the next-tick behaviour: the run is opened at the
     * grant and closes on the first tick strictly later than the grant, and
     * the stage sequence stays EXECUTING at the grant, COMPLETED at the close.
     * A non-zero duration lets the run report ACCEPTED at the grant,
     * EXECUTING on the first tick after the grant and inside the interval,
     * and COMPLETED with SUCCESS on the first tick strictly later than the
     * end of the interval.
     *
     * A CONTINUOUS Function reads the same field as the interval the device
     * takes to get operation STARTED, not as the length of the run: the start
     * request completes at the end of it and the Function runs on until a stop
     * ends it (§ Operations' CONTINUOUS row). Its mirror is
     * stop_duration_usec below. */
    uint32_t activation_duration_usec;
    /* How long the device takes to get a CONTINUOUS Function's operation
     * STOPPED after a stop request, measured from the request's receipt: the
     * mirror of the interval above, and read only by the CONTINUOUS pattern,
     * because § Stops answers a deactivate of a running function from the
     * device's answer rather than on arrival. 0 means the device stops it as
     * the request is processed, so the stop completes at receipt. Scaled by
     * bench_time_scale like every other device-truth wait on the row. */
    uint32_t stop_duration_usec;
    /* How long, once the Function has arrived at a state it may act from, the
     * simulated device takes to act on its own account: the condition a
     * Self-activating Function detects, put on the row as a wait so the
     * injected clock is what proves it. Read only for a Function that
     * advertises PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING and is in a state
     * PAYLOAD_STATE.self_activation reports ENABLED for; a change out of that
     * state cancels the wait and a change back into it starts a fresh one.
     * A Function that advertises the capability with no wait here is one the
     * simulation holds still: it never acts unless it is asked. Scaled by
     * bench_time_scale like every other device-truth wait on the row. */
    uint32_t self_activation_delay_usec;
    /* The `cancelResponseMsec` this Function declares for its generic
     * operations: how long after receiving a PAYLOAD_OPERATION_CANCEL the
     * manager owes the requester an answer. § Cancellation puts the number on
     * the declaration rather than in the protocol — "the Payload Manager
     * answers within the `cancelResponseMsec` that the action, or the
     * `genericOperations` entry, declares" — and this manager publishes no
     * catalogue (ADR-0005), so the declaration is this row. 0 declares no
     * cancellable generic operation, which step 6 of § Cancellation answers
     * UNSUPPORTED with the target's current stage. Scaled by
     * bench_time_scale like every other device-truth wait on the row. */
    uint32_t cancel_response_usec;
    /* How long the simulated device takes to answer a stop request for a
     * cancellable operation, measured from the cancel's receipt: the winch
     * controller of the *Cancel Not Decided in Time* diagram, which "needs two
     * seconds to decide whether its brake can hold the load". Without a device
     * wait of its own the bound is never crossed and the refusal at the bound
     * is unreachable, exactly as an Activation with no duration left no room
     * for a run to be stopped in. 0 means the device answers as the cancel is
     * processed, so the manager answers CANCELLING at receipt. Scaled by
     * bench_time_scale. */
    uint32_t cancel_decision_usec;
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
    /* The replenishment epoch the board observes for this store: it rises
     * when the spent units are restocked or the loaded item is replaced, and
     * a change is what replenishes a spent unit — never a reset or a state
     * change. Board-supplied configuration, as every epoch is: the restart
     * ticket keeps it rising across reboots the same way it does the instance
     * epoch. Begins at 1; 0 means unknown. */
    uint32_t resource_replenishment_epoch;
    /* The Safe separation timer's window as device data: how long after an
     * Activation arming is not yet permitted — this device's arm delay. 0
     * means the payload opens no window. The core holds no duration of its
     * own, not the legacy ESAD timeline's thirty seconds, and the duration
     * leaves the seam scaled by bench_time_scale below. */
    uint32_t safe_separation_duration_usec;
    uint8_t function_count;
    struct pm_function_config functions[PM_MAX_FUNCTIONS];
    /* ---- Fault injection ----
     *
     * The misbehaviour is triggered from a seeded timer, so one seed replays
     * one run exactly. The seed arrives here as configuration: the core never
     * calls a random source of its own, so the same seed, the same injected
     * clock sequence and the same inbound traffic emit the same messages. */
    uint8_t fault_profile; /* enum pm_fault_profile; OFF unless a table says so */
    uint32_t fault_seed;   /* the whole source of randomness, from configuration */
    /* The seeded gap between the payload being armed and a fault landing, and
     * between a fault clearing and the next one: the core draws uniformly
     * from this closed range, so max of min is a fixed delay. These are bench
     * data and are configured outright, not scaled. */
    uint32_t fault_gap_min_usec;
    uint32_t fault_gap_max_usec;
    /* How long a self-clearing fault holds before it expires on its own
     * timer. Unused by the Fail-safe class, which holds until restart. */
    uint32_t fault_clear_hold_usec;
    /* The factor a bench run scales the device-truth waits by — the arm delay,
     * which is the Safe separation timer — so a full fault-and-rearm cycle
     * does not cost thirty seconds of waiting. 1.0 shows the truth and is what
     * a payload table carries; 0 is read as 1, so a table that never heard of
     * the field still shows the truth. */
    float bench_time_scale;

    /* The interval an interval of 0 restores, per report type. All zero is
     * the unsolicited default: startup, change and renewal only, so giving a
     * payload type a default stream is a data change here. */
    uint32_t default_interval_usec[PM_STREAM_KIND_COUNT];
    /* ---- Output-path capacity: the Bench link ----
     *
     * "Each output path has a configured budget for periodic reports, a
     * reserve for command, protocol, change-driven, and safety-relevant
     * traffic, and a maximum inventory of every record type a wildcard can
     * select" (Querying and Streaming Reports). This manager drives one
     * output path, the Bench link, so the three numbers live on its row.
     *
     * bench_link_periodic_budget_fps is what the whole periodic schedule
     * must fit inside, counted in complete frames per second: before a
     * positive interval is accepted the worst-case load of the whole
     * schedule is computed against it, and over budget the answer is
     * MAV_RESULT_TEMPORARILY_REJECTED with every existing rule unchanged.
     * The reserve is the rest of the link's real capacity that the schedule
     * does not claim — command acks, protocol frames, change-driven reports,
     * safety-relevant traffic and the Renewal duty ride it, so renewals
     * "come from the reserve ... not from a stream rule", suspending or
     * removing a rule never stops them, and one-shot replies are answered
     * "only from the budget that the schedule leaves spare, never the
     * reserve". It is what the periodic budget leaves over, not a separate
     * number this row carries: the core never spends the reserve, so it has
     * nothing to read. bench_link_max_wildcard_inventory is the worst
     * case a wildcard is charged at — the inventory a wildcard may select,
     * not the count that happens to exist right now.
     * bench_link_reply_window_usec is the window a one-shot reply must fit
     * its replies within (the spec's example is 2 s; 0 reads as 2 s).
     * A budget of 0 reads as no cap, and an inventory of 0 charges
     * wildcards at what exists; a configured row carries real numbers so
     * the refusal and the suspension path are reachable. */
    uint32_t bench_link_periodic_budget_fps;
    uint16_t bench_link_max_wildcard_inventory;
    uint32_t bench_link_reply_window_usec;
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
 * command-detonate and proximity — sharing a one-unit resource pool.
 * `proximity` is this manager's self-activating Function: it is the one Function
 * on the shipped rows that advertises PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING,
 * and the one whose row sets a detection wait, so it is the Function that acts
 * without a request and is reported under PAYLOAD_CHANGE_SOURCE_FUNCTION. */
extern const struct pm_config pm_config_bomb;

/* The firearm: payload id 10, two cargo-dispensing multiple-use Modes —
 * semi-auto and full-auto — sharing one magazine, full-auto spending a burst
 * per Activation. */
extern const struct pm_config pm_config_firearm;

/* The dropper: payload id 12, one cargo-release multiple-use Function with its
 * own pool of Units, a continuous marker light, and an indefinitely repeatable
 * grab hook that draws nothing from the pool. */
extern const struct pm_config pm_config_dropper;

/* Outbound messages the core wants sent, collected for the caller. Entry
 * points reset the set, then append; the caller drains msgs[0..count) after
 * each call and transmits them in order. */
struct pm_emit {
    mavlink_message_t msgs[PM_MAX_EMIT];
    uint8_t count;
};

struct pm_function_state {
    uint8_t activation_state; /* PAYLOAD_ACTIVATION_STATE ladder position */
    /* The current value of the Function's writable profile property, booted
     * from the entry's initial at init and at every Instance restart —
     * Instance state like everything else here (issue #36). */
    int32_t profile_value;
    /* What moved this Function onto the state every report of it carries: the
     * cause of the most recent lifecycle change and the requester behind it
     * where a request caused it (PAYLOAD_CHANGE_SOURCE). Held per Function
     * and re-set on every transition, so a report — change-driven, renewed or
     * pulled — always names the change it is reporting and never the first
     * one since boot. Zero is PAYLOAD_CHANGE_SOURCE_UNKNOWN with the
     * requester pair 0: no change observed in this Instance, which is how a
     * Function boots. */
    uint8_t change_source;                /* PAYLOAD_CHANGE_SOURCE */
    uint8_t change_requester_system_id;   /* 0 unless a request caused it */
    uint8_t change_requester_component_id;
    /* When a Self-activating Function acts on its own account next: the change
     * that put it onto a state it may act from starts its row's detection wait
     * here, so the act is timed from that change and not from the tick the
     * manager happens to notice it on. 0 means no wait is running — the
     * Function is not in a state it may act from, or its row never acts
     * unrequested. Cleared when the act opens its run. */
    uint64_t self_due_usec;
    uint32_t report_sequence; /* rises with every state report for this Function */
    /* The renewal duty, from the safety reserve: set by any state change and
     * kept by the tick independently of the stream rule table. */
    bool renewal_pending;
    uint64_t next_renewal_usec;
    uint64_t renewal_until_usec;
    uint32_t resource_report_sequence; /* rises with every pool report for it */
    /* Set when an accepted Activation starts its run; the run ends on the
     * first tick later than this instant, unless a stop preempts it first. */
    uint64_t activating_since_usec;
    /* End of the Activation's configured interval on the monotonic clock,
     * scaled from the Function's activation_duration_usec by the payload
     * row's bench factor. The run closes on the first tick strictly later
     * than this. A zero duration stores the same instant as
     * activating_since_usec, so the close is on the first tick strictly later
     * than the grant — the next-tick behaviour the zero-duration row wants. */
    uint64_t activating_until_usec;
    /* ---- A stop in flight against a running CONTINUOUS Function ----
     *
     * § Stops: a stop of a running Function "is always attempted on the
     * device" and completes from the device's answer, never on arrival, because
     * the states that answer a deactivate on arrival are DISARMED, ARMED,
     * INACTIVE and COMPLETED. So the request is answered EXECUTING, the
     * Function reports DEACTIVATING, and the stop completes on the observation
     * that the operation has stopped — which is the first tick strictly later
     * than the row's stop_duration_usec, the same clock discipline as the start
     * interval and the Safe separation window. stop_final_state is the state
     * the stop leaves the Function in: ARMED when it stays armed, INACTIVE when
     * it cannot be armed, DISARMED for a disarm (§ Operations' CONTINUOUS row,
     * § Stops). */
    bool stop_pending;
    uint64_t stop_due_usec;
    uint8_t stop_final_state;
    /* ---- A cancellation in flight against this Function's run ----
     *
     * § Cancellation: a cancel for a cancellable outstanding operation is
     * answered within the Function's declared `cancel_response_usec`, with the
     * target's current stage and CANCEL_REFUSED when the device has not
     * decided by then, and with CANCELLING when the device's answer lands and
     * CANCELLED once the stop has taken effect. The state of that exchange
     * belongs to the run, not to the operation record: the record keeps the
     * stage the run has reached, and these fields say a cancel is waiting on
     * the device and when each answer is due. Cleared when the run ends, by
     * the cancellation or by anything else. */
    bool cancel_pending;
    /* The cancel's own request_time_usec, echoed in every status that answers
     * it, and the packet source of the cancel, which is where those statuses
     * go (a cancel may come from a station other than the requester). */
    uint64_t cancel_time_usec;
    uint8_t cancel_target_system_id;
    uint8_t cancel_target_component_id;
    /* The cancel's requester identity, which is the requester the state
     * report that ends the cancelled run names behind the change (§ Operations,
     * PAYLOAD_CHANGE_SOURCE_REQUEST: "The change requester fields identify its
     * original requester"). It differs from the packet source above only
     * behind a trusted gateway. */
    uint8_t cancel_requester_system_id;
    uint8_t cancel_requester_component_id;
    /* Receipt plus the declared bound: due on the first tick at or later than
     * this, since an answer at exactly the bound is still "within" it. */
    uint64_t cancel_bound_due_usec;
    /* Receipt plus the device's own decision wait: the CANCELLING answer is
     * due at or later than this, and the cancellation has taken effect on the
     * first tick strictly later — the device's "stopping" and its "stopped"
     * are two observations of the run, as the diagram shows them. */
    uint64_t cancel_decision_due_usec;
    bool cancel_bound_answered;
    bool cancel_cancelling_reported;
};

/* The payload's one resource pool: units shared by every Function that
 * advertises the resource capability, scoped to the payload and its instance
 * epoch and identified by the configuration's resource id. Not a
 * per-Function quantity — spending through one Mode empties what the other
 * Mode has to draw on. */
struct pm_resource_pool {
    uint32_t remaining_count;
    /* The replenishment epoch last observed from configuration; a change
     * refills the pool and is shown in every pool report. */
    uint32_t replenishment_epoch;
};

/* One inhibit record's state, one row per entry of enum pm_inhibit_index:
 * raised marks a record that has existed this Instance — a client
 * is told nothing about a record that has never been raised. active is the
 * condition as last observed: for the safe separation timer it holds while
 * the window is open, and the window clears on the first tick strictly later
 * than its end, so a countdown reading of exactly 0 never accompanies a
 * clear — only a current report showing CLEAR does. report_sequence rises
 * with every inhibit report for this record, so the copies filed under
 * several Functions and the rule's scheduled copies share one ordering the
 * client can deduplicate on (inhibit_id, report_sequence). */
struct pm_inhibit_record {
    bool raised;
    bool active;
    /* End of the safe separation window on the monotonic clock; unused by
     * link loss, which holds until the link returns. */
    uint64_t until_usec;
    uint32_t report_sequence;
    /* The record's own share of the Renewal duty, shaped like a Function's:
     * open while the record is held, a tail after it clears (§11). */
    bool renewal_pending;
    uint64_t next_renewal_usec;
    uint64_t renewal_until_usec;
};

/* The simulated payload's own misbehaviour, on its seeded timer. active is the
 * one condition the health, availability and inhibit-record axes are read
 * against, so the three never disagree. holds_until_restart marks the
 * Fail-safe class: nothing short of a restart clears it, which the inhibit
 * record says with PAYLOAD_INHIBIT_STATE_FAULT rather than ACTIVE.
 * restart_requested is the demand the board owes a Fail-safe — the real device
 * reboot the restart ticket provides, which drops the bench link and makes the
 * gap visible in the log — and the restart clears the demand.
 *
 * The generator is the core's own, seeded from fault_seed and stepped only by
 * these entry points: no rand(), no clock reading, so a replay needs nothing
 * but the seed, the clock sequence and the inbound traffic. next_strike_usec of
 * 0 means the timer has not been armed yet: it arms on the first tick and
 * again at every restart, each Instance drawing its own sequence from the same
 * configured seed. */
struct pm_fault_state {
    bool active;
    bool holds_until_restart;
    bool restart_requested;
    bool next_is_fail_safe; /* BOTH_IN_ONE_LOG: self-clearing first, then Fail-safe */
    uint64_t next_strike_usec;
    uint64_t raised_at_usec;
    uint64_t clears_at_usec;
    uint32_t rng_state;
    uint32_t strikes;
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
    /* The fields § Repeated Requests and Records compares for an exact replay,
     * kept so a repeat can be told from the recorded request: a different
     * lifetime or input is "any other field differs" — UNKNOWN + DUPLICATE — not
     * a replay. request_time_usec and time_basis are excluded: a resend
     * re-stamps when it left, so those naturally differ on an identical repeat.
     * input_len is compared as a field and input only over its first input_len
     * bytes (all 64 when input_len exceeds 64), exactly as the clause says. */
    uint32_t valid_for_msec;
    uint8_t input_len;
    uint8_t input[64];
    uint8_t stage;                 /* PAYLOAD_OPERATION_STAGE, the recorded outcome */
    uint16_t result;               /* PAYLOAD_OPERATION_RESULT, the recorded outcome */
    /* The canonical-JSON output a completed profile read produced, held so a
     * repeat replays "the recorded stage, result, and output" (Repeated
     * Requests and Records) even after the property has been written again.
     * 0 for every request that carries no output. */
    uint8_t output_len;
    uint8_t output[64];
    /* The monotonic time the manager produced the last status it reported for
     * this request, so a replay carries that original time rather than the
     * replay's (Repeated Requests and Records). Zero means no status has been
     * sent for the request yet, so the replay carries the replay time. */
    uint64_t result_time_usec;
    /* Next hop recorded from the request's packet source, so a status for a
     * run that ends on a later tick reaches the same address as the answer
     * sent at request time. */
    uint8_t target_system_id;
    uint8_t target_component_id;
    /* With a PREEMPTED outcome: the cause of the stop and who sent it, as
     * PAYLOAD_OPERATION_STATUS names them. Zero on every other outcome. */
    uint8_t preempting_change_source;  /* PAYLOAD_CHANGE_SOURCE */
    uint8_t preempting_system_id;
    uint8_t preempting_component_id;
};

/* A request key whose record the round-robin store overwrote to make room:
 * the key stays recognised so a repeat is not run as a new request, but the
 * outcome is no longer held, so the repeat answers UNKNOWN + DUPLICATE
 * (Repeated Requests and Records). */
struct pm_released_key {
    bool used;
    uint8_t requester_system_id;
    uint8_t requester_component_id;
    uint32_t session_id;
    uint32_t request_id;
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
    /* The revision every Function's descriptor carries in this Instance
     * epoch: PAYLOAD_INFO reports it, and step 10 of § Processing Order
     * compares a PROFILE request's descriptor_revision against it, refusing
     * PROFILE_MISMATCH when the request names 0 or another revision (issue
     * #36). It starts at 1 within an Instance epoch and would rise with each
     * description change; the shipped table is compile-time constant, so it
     * never changes within one here — the per-epoch value is real state now,
     * not a macro a Client must trust. */
    uint32_t descriptor_revision;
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
    struct pm_released_key released_keys[PM_MAX_RELEASED_KEYS];
    uint8_t next_released_key;
    struct pm_function_state functions[PM_MAX_FUNCTIONS];
    /* The one payload-level resource pool the resource-capable Functions
     * spend from. */
    struct pm_resource_pool pool;
    /* The inhibit records, one per row of the descriptor table in
     * payload_manager.c, indexed by enum pm_inhibit_index: the Safe
     * separation timer, opened by an accepted Activation; link loss,
     * observed by the board through payload_manager_report_link; and the
     * fault the seeded timer raises. Payload-level conditions: each report
     * is filed under every Function that advertises the inhibit capability
     * and the client deduplicates on inhibit_id. Currency is by change and
     * by rule: open and close emit a report of their own, and an installed
     * PAYLOAD_INHIBIT rule keeps the record fresh so a lost change report is
     * recovered on the next interval. */
    struct pm_inhibit_record inhibits[PM_INHIBIT_COUNT];
#if PGM_BENCH
    struct pm_fault_state fault_state;
#endif
    /* ---- Served documents: the read-only File Transfer server ----
     *
     * The payload catalogue document and the general metadata file that
     * COMPONENT_METADATA names, both generated from this row at init and
     * byte-stable for the manager epoch after that, so a Client can cache
     * by CRC. The catalogue carries what ICD §4 and §5 fix: identity, the
     * private type keys, the inhibit records and the measurement; the
     * events metadata file (issue #33) defines the events the bound profile
     * names, under their composed wire ids. */
    uint8_t catalogue_bytes[PM_CATALOGUE_BYTES];
    uint8_t metadata_bytes[PM_METADATA_BYTES];
    uint8_t events_bytes[PM_EVENTS_BYTES];
    uint16_t catalogue_len;
    uint16_t metadata_len;
    uint16_t events_len;
    uint32_t catalogue_crc32;
    uint32_t metadata_crc32;
    uint32_t events_crc32;
    /* The one open FTP read session: 0 is none, a new OpenFileRO replaces
     * what was open, and session numbers only repeat after 255 opens. */
    uint8_t ftp_session;
    uint8_t ftp_session_file; /* served-file index the session holds open */
    uint8_t ftp_next_session;
    /* The correlation key (command parameters 4 and 5) of the
     * PAYLOAD_CATALOGUE_STATUS being answered right now; emit_catalogue_status
     * consumes it, so streamed and broadcast statuses carry 0. */
    uint32_t catalogue_request_id;
    uint32_t catalogue_session_id;
    /* Rises with every countdown measurement report; the measurement the safe
     * separation timer links, one stream, client deduplicates the copies
     * filed under several Functions on (measurement_id, report_sequence). */
    uint32_t measurement_report_sequence;
    /* ---- Events (issue #33) ----
     *
     * The Events interface's state for this component: the sequence every
     * new EVENT takes, wrapping at 16 bits, and the retransmit buffer of
     * the frames most recently put on the wire. The sequence belongs to
     * the sending component, not to an Instance (Events): an instance-only
     * restart keeps counting, and only a manager init resets it — the
     * reset flag then rides the next CURRENT_EVENT_SEQUENCE broadcast and
     * no later one. Events ride the output path's change-driven reserve:
     * never scheduled, never capacity-suspended. */
    uint16_t event_sequence;
    bool event_reset_flag;
    mavlink_message_t event_ring[PM_EVENT_RING];
    uint8_t event_next;  /* slot the next event writes */
    uint8_t event_count; /* events held, saturating at PM_EVENT_RING */
    uint64_t last_event_seq_usec; /* last CURRENT_EVENT_SEQUENCE broadcast */
    /* Stream rules installed with MAV_CMD_SET_MESSAGE_INTERVAL, inspected on
     * every tick so a rule change takes effect without a restart. */
    struct pm_stream_rule rules[PM_MAX_STREAM_RULES];
    /* Rises with every rule install and replace: the order capacity
     * suspension goes among equals is "the most recently installed first",
     * and this is the timestamp that order reads. */
    uint64_t next_rule_install_seq;
    /* Rate limit for the STATUSTEXT a suspended or resumed rule earns: the
     * last capacity text's time, and whether one has been sent at all
     * (Querying and Streaming Reports). */
    bool capacity_text_sent;
    uint64_t last_capacity_text_usec;
    /* The rule the scheduled emission pass is visiting right now, non-NULL
     * only inside emit_scheduled_reports. Emission is per record, not per
     * rule: where several rules match one record the shortest interval wins
     * and the record has one schedule (Querying and Streaming Reports), so a
     * report route puts a matched record on the wire only for the one rule
     * that schedules it. */
    const struct pm_stream_rule *pass_rule;
    /* Which inhibit records already went out this tick — renewed by the
     * Renewal duty or reported by a change — one bit per
     * enum pm_inhibit_index. Cleared at the top of every tick, so a stale
     * bit cannot outlive the tick that set it; read only inside a scheduled
     * pass, where a due PAYLOAD_INHIBIT rule takes that copy as its
     * scheduled observation, as §10 records for PAYLOAD_STATE. */
    uint8_t reported_inhibit_mask;
    /* Operator control (development.xml CONTROL_STATUS), applied at step 5 of
     * the Processing Order (§ Operator Control). military.xml includes only
     * common.xml, so CONTROL_STATUS is not in this build's generated dialect
     * and the core decodes the latest system-manager status by hand from the
     * raw payload. control_active is false until that status arrives, and for
     * as long as it is the manager applies no control and never reports
     * NOT_IN_CONTROL — a bench that never sends CONTROL_STATUS is unaffected.
     * control_gcs_main names the system in control (0: none); the list is the
     * secondary controlling systems kept with it for multi-owner mode. */
    bool control_active;
    uint8_t control_gcs_main;
    uint8_t control_gcs_secondary[PM_CONTROL_STATUS_SECONDARY];
};

/* Starts the manager against a configuration. Emits nothing yet: unsolicited
 * intervals default to zero, so heartbeat, change reports and the renewal
 * duty of a live Function are the only unsolicited traffic. */
void payload_manager_init(struct payload_manager *pm, const struct pm_config *cfg);

/* The startup announcement for a Client that never asks: one
 * PAYLOAD_CATALOGUE_STATUS and each function's PAYLOAD_INFO, broadcast
 * unsolicited, which the generic service says a Payload Manager sends after
 * startup and whenever they change. The descriptors here are compile-time
 * constants and the catalogue is pinned to the build row's one document, so
 * there is never a later change to push and this call is the whole of that
 * duty. The board calls it right after payload_manager_init, once signing
 * is wired, so the frames go out signed when signing is on. */
void payload_manager_announce_startup(struct payload_manager *pm,
                                      uint64_t now_usec, struct pm_emit *out);

/* Restart the device-side Instance only — the cheap mode the configuration
 * option selects for scripted runs. The instance epoch rises (and the board
  * is asked to persist it), the Functions boot disarmed with fresh report
  * sequences and a change source of POLICY, no renewal duty and no Activation
  * run in flight, the pool is
 * re-scoped to the new epoch and refilled from the configured store, and the
 * operation records are forgotten; the installed stream rules and the manager
 * epoch stay, so a Client that reads PAYLOAD_CATALOGUE_STATUS sees the same
 * manager epoch and keeps its schedule. A real device reboot is instead the
 * board calling payload_manager_init again: every rule is gone and the
 * manager epoch has moved on. Emits nothing itself; startup reports arrive
 * with the renewal duty. */
void payload_manager_restart_instance(struct payload_manager *pm,
                                      uint64_t now_usec, struct pm_emit *out);

/* Periodic duty, called by the board at its poll rate with the monotonic
 * clock in microseconds. Emits the heartbeat; runs the seeded fault timer,
 * landing a fault or expiring a self-clearing one, each a change on the health
 * and availability axes and on the fault's own inhibit record; ends any
 * Activation run whose time is up, reporting the Function completed when the
 * pool holds nothing and answering the recorded operation, and ends a run the
 * fault landed inside as FAILED with FAULT (§ Operations) rather than
 * completing it; answers a cancellation in flight against a run — the target's
 * current stage with CANCEL_REFUSED once the Function's declared
 * `cancel_response_usec` has passed with the device still undecided,
 * CANCELLING when the device's answer lands, and the run closed CANCELLED with
 * CANCELLED on the observation after that (§ Cancellation); closes the Safe
 * separation timer on the first tick strictly later than its window end,
 * emitting the record's CLEAR report as a change; runs the state reports due
 * from the renewal duty; and emits every report due under an installed stream
 * rule. The
 * countdown measurement rides rules and requests only: the dialect sends a
 * measurement value on request or on schedule, so a live countdown requires
 * the client to install a PAYLOAD_MEASUREMENT rule.
 * A changed replenishment epoch in the configuration refills the pool here
 * and lifts completed Functions; that lift is a state change and so re-anchors
 * the renewal duty, which carries the new state to the wire.
 *
 * Renewal duty (contract): a Function in arming, armed, activating, active or
 * deactivating renews its state report at no more than half the validity
 * period the report carries; a Function that has left those conditions keeps
 * renewing the new state for three validity periods, then goes quiet — except
 * a Function advertising self-activation, which has no quiet: it advertises a
 * change anyone can wait for it to make on its own, so its state is kept
 * current in every state, disarmed and completed included. The
 * renewals come from the safety reserve — they are not stream rules and are
 * unaffected by what the client installs. Where a renewal and a due
 * PAYLOAD_STATE rule report collide on one tick for one Function, the renewal
 * is sent and the rule takes that same copy as its scheduled observation:
 * one report on the wire, and the rule's rhythm carries on. A run ending this
 * tick reports and re-anchors the duty first, so its completion report is the
 * single copy and a Function that enters and leaves the live state inside one
 * tick neither loses its report nor sends two.
 *
 * Self-activation (contract): a Function advertising self-activation whose
 * row's detection wait has run out acts on its own account while it is in the
 * state it may act from — armed, or inactive for a Function that cannot be
 * armed. The act is an Activation in everything but the request: it spends a
 * Unit from the payload's pool and reports the pool, opens a run on the
 * Function's own Activation duration that this same tick closes as usual, opens
 * the Safe separation window, moves the Function's state report out under
 * PAYLOAD_CHANGE_SOURCE_FUNCTION with the change requester pair 0, and
 * re-anchors the renewal duty. It answers no request, so it emits no
 * PAYLOAD_OPERATION_STATUS, and it moves no other Function (ADR-0004). A
 * Function the fault has hold of, or one with nothing left to spend, does not
 * act and keeps its wait for later.
 *
 * Heartbeat mirror rule (contract): HEARTBEAT.custom_mode mirrors activation
 * state as a convenience for a generic ground station, never an authority.
 * Each Function reports its own ladder position in its own PAYLOAD_STATE; the
 * single heartbeat cannot show two Functions at once, so where they differ
 * custom_mode carries the most advanced activation state across them — most
 * advanced by ladder position, not by codeword number, which is what
 * payload_manager_most_advanced_activation_state states. A client that needs
 * per-Function state reads PAYLOAD_STATE, not the heartbeat. */
void payload_manager_tick(struct payload_manager *pm, uint64_t now_usec,
                          struct pm_emit *out);

/* The heartbeat mirror rule as one exported function, so the board's led and
 * the core's heartbeat cannot drift into two rules: returns the codeword of
 * the most advanced activation state across the Functions, ranked by ladder
 * position (DISARMED < ARMING < ARMED < INACTIVE < DEACTIVATING < ACTIVATING
 * < ACTIVE < COMPLETED; UNKNOWN and unrecognised values lowest), because the
 * codewords themselves do not rise with the ladder. The heartbeat carries this
 * in custom_mode; the board reads the same value for indication, never the
 * other way round. */
uint8_t payload_manager_most_advanced_activation_state(const struct payload_manager *pm);

/* The board's observation of the bench link. down=true raises the link-loss
 * inhibit record (reason COMMUNICATION, no linked measurement) and emits its
 * report; down=false clears it and emits a CLEAR report. A repeat of the
 * state already recorded changes nothing and emits nothing. Arming is refused
 * with the inhibited result while the record is active, as it is during the
 * safe separation window. The record is payload-level: like every inhibit
 * report it is filed under each Function that advertises the inhibit
 * capability. This stays on the one seam — the same core, driven from the
 * host test like every other entry point. */
void payload_manager_report_link(struct payload_manager *pm, bool down,
                                 uint64_t now_usec, struct pm_emit *out);

/* Whether the payload owes the bench a restart: true from the moment a
 * Fail-safe lands until a restart clears it. The core decides that a restart
 * is needed and says so here; the board performs it, because the reboot is the
 * board's to make (src/main.c board_restart: sys_reboot by default, which
 * drops the bench link and forces the host to re-enumerate, or the
 * instance-only restart the configuration option selects). Not a second seam —
 * a query on this one, reachable from the host test like every other. */
bool payload_manager_needs_restart(const struct payload_manager *pm);

/* Moves which Function an operator input drives. This is a local act on the
 * device: it changes no Function's arming and emits nothing at all, which is
 * why changing the selected Mode can never arm or disarm anything. It takes
 * no emit collection because it has nothing to put in one. */
void payload_manager_select_function(struct payload_manager *pm,
                                     uint16_t function_id);

/* One inbound MAVLink message from the bench link. The core answers what it
 * knows (REQUEST_MESSAGE report pulls, SET_MESSAGE_INTERVAL rule changes,
 * TIMESYNC, PAYLOAD_OPERATION_REQUEST, PAYLOAD_OPERATION_CANCEL, the
 * read-only FILE_TRANSFER_PROTOCOL server and REQUEST_EVENT retransmissions)
 * into out,
 * answers a command it cannot carry or does not know with the matching
 * COMMAND_ACK result, and ignores the rest — including an ESAD-specific frame
 * a legacy client puts on the connector, which nothing consumes now: the ESAD
 * track lives below the connector, and the board neither assembles nor decodes
 * it. An operation request is answered with PAYLOAD_OPERATION_STATUS, never
 * with a COMMAND_ACK. The probe — an operation request with NONE — completes at
 * once with SUCCESS and changes nothing: no gate (capability, fault, inhibit)
 * refuses it, and its status answers the current Instance through the epoch
 * fields. With the signing switch on, an unsigned frame other than
 * SETUP_SIGNING is dropped here without an answer, per the dialect's rule. */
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
