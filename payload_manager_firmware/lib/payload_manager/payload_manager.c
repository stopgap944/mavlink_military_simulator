#include "payload_manager.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The served documents are built by init and defined below, next to the
 * catalogue status that reports their CRC. */
static void build_catalogue_document(struct payload_manager *pm);
static void build_general_metadata(struct payload_manager *pm);
static void build_events_document(struct payload_manager *pm);

/* Defined with the events machinery below: puts one bound event on the
 * change-driven reserve when its occurrence happens, silent when the
 * Function's profile does not bind it. The seeded faults below are among
 * its callers. */
static void emit_bound_event(struct payload_manager *pm, uint8_t fn_index,
                             uint16_t event_id, uint8_t log_levels,
                             uint64_t now_usec, struct pm_emit *out);

/* CONTROL_STATUS (id 512) is a development.xml message, and military.xml
 * includes only common.xml, so it is absent from this build's generated
 * dialect: the message id and the fields the manager needs are named here and
 * read from the raw payload (§ Operator Control). The wire layout is flags at
 * 0, gcs_main at 1, and the ten gcs_secondary system ids at 2, twelve bytes
 * in all; the SYSTEM_MANAGER bit marks the system manager's own status. */
#define PM_MSG_ID_CONTROL_STATUS         512
#define PM_CONTROL_STATUS_LEN            12
#define PM_CONTROL_STATUS_SYSTEM_MANAGER 0x01

/* The events each row's profile binds (issue #33), named by their 24-bit
 * eventId within the profile; the wire id composes the eventScope — the
 * sending component's own component id, § Event Bindings' default — with
 * the eventId. These three are the change-driven occurrences the simulation
 * can actually observe: an accepted Activation run completing on the
 * Function that binds them, and the seeded fault landing and clearing. */
#define PM_EVENT_SUB_ACTIVATION_COMPLETED 1u
#define PM_EVENT_SUB_FAULT_RAISED         2u
#define PM_EVENT_SUB_FAULT_CLEARED        3u

/* EVENT.log_levels: 4 bits internal, 4 bits external, the levels the Events
 * interface names. A completion informs, a fault landing warns, its
 * clearing is a notice. */
#define PM_EVENT_LOGS_INFO    ((6u << 4) | 6u)
#define PM_EVENT_LOGS_WARNING ((4u << 4) | 4u)
#define PM_EVENT_LOGS_NOTICE  ((5u << 4) | 5u)

/* The capability profiles bound to the rows (issue #36), one per row and
 * bound to that row's first Function: the minimum content that proves the
 * mechanism — one action with a lifecycleEffect, one writable integer
 * property, one read-only string property, and the three bound events of
 * issue #33, the same in every row — and each row's action carries a
 * different effect so the move is shown to be row data: the bomb's
 * `detonate` runs like ACTIVATE, the firearm's `ready` like ARM, the
 * dropper's `stow` like DEACTIVATE (a profile stop) — those three names are
 * this comment's shorthand for action 1; the row data carries ids and
 * effects only. The read-only string
 * carries this row's device identity; the bomb's is deliberately longer than
 * 64 bytes so a read of it answers OUTPUT_TOO_LARGE and the other rows read
 * theirs whole. The other Functions bind no profile: a PROFILE request to
 * them resolves to "no bound profile declares that identifier" —
 * UNKNOWN_ACTION, not a blanket UNSUPPORTED — and emits no events, because
 * § Events lets a payload's events reach a Client only through the profile
 * that binds them. */
static const struct pm_profile_entry bomb_profile_entries[] = {
    { .id = 1, .binding_id = 1, .item = PM_PROFILE_ITEM_ACTION,
      .lifecycle_effect = PAYLOAD_OPERATION_ACTIVATE },
    { .id = 2, .binding_id = 2, .write_binding_id = 3,
      .item = PM_PROFILE_ITEM_INT_READ_WRITE,
      .minimum = 1, .maximum = 8, .initial = 3 },
    { .id = 3, .binding_id = 4, .item = PM_PROFILE_ITEM_STR_READ,
      .string_value = "com.teensy-mavlink.bomb.factory-programmed-output-setting-string" },
    { .id = PM_EVENT_SUB_ACTIVATION_COMPLETED, .binding_id = 5,
      .item = PM_PROFILE_ITEM_EVENT },
    { .id = PM_EVENT_SUB_FAULT_RAISED, .binding_id = 6,
      .item = PM_PROFILE_ITEM_EVENT },
    { .id = PM_EVENT_SUB_FAULT_CLEARED, .binding_id = 7,
      .item = PM_PROFILE_ITEM_EVENT },
};

static const struct pm_profile_entry firearm_profile_entries[] = {
    { .id = 1, .binding_id = 1, .item = PM_PROFILE_ITEM_ACTION,
      .lifecycle_effect = PAYLOAD_OPERATION_ARM },
    { .id = 2, .binding_id = 2, .write_binding_id = 3,
      .item = PM_PROFILE_ITEM_INT_READ_WRITE,
      .minimum = 1, .maximum = 5, .initial = 2 },
    { .id = 3, .binding_id = 4, .item = PM_PROFILE_ITEM_STR_READ,
      .string_value = "firearm-semi-auto-A02" },
    { .id = PM_EVENT_SUB_ACTIVATION_COMPLETED, .binding_id = 5,
      .item = PM_PROFILE_ITEM_EVENT },
    { .id = PM_EVENT_SUB_FAULT_RAISED, .binding_id = 6,
      .item = PM_PROFILE_ITEM_EVENT },
    { .id = PM_EVENT_SUB_FAULT_CLEARED, .binding_id = 7,
      .item = PM_PROFILE_ITEM_EVENT },
};

static const struct pm_profile_entry dropper_profile_entries[] = {
    { .id = 1, .binding_id = 1, .item = PM_PROFILE_ITEM_ACTION,
      .lifecycle_effect = PAYLOAD_OPERATION_DEACTIVATE },
    { .id = 2, .binding_id = 2, .write_binding_id = 3,
      .item = PM_PROFILE_ITEM_INT_READ_WRITE,
      .minimum = 1, .maximum = 8, .initial = 1 },
    { .id = 3, .binding_id = 4, .item = PM_PROFILE_ITEM_STR_READ,
      .string_value = "dropper-release-A01" },
    { .id = PM_EVENT_SUB_ACTIVATION_COMPLETED, .binding_id = 5,
      .item = PM_PROFILE_ITEM_EVENT },
    { .id = PM_EVENT_SUB_FAULT_RAISED, .binding_id = 6,
      .item = PM_PROFILE_ITEM_EVENT },
    { .id = PM_EVENT_SUB_FAULT_CLEARED, .binding_id = 7,
      .item = PM_PROFILE_ITEM_EVENT },
};

/* The bomb payload table: two vendor-defined single-use Functions, each
 * accepting arm, disarm, activate, deactivate, reset, self-test and
 * resource, sharing a one-unit resource pool. */
const struct pm_config pm_config_bomb = {
    .system_id = 2,
    .component_id = 190,
    .payload_id = 11,
    .payload_category = PAYLOAD_CATEGORY_EFFECTOR,
    .payload_label = "bomb",
    .resource_id = 1,
    .resource_capacity = 1,
    .resource_replenishment_epoch = 1,
    /* Device data, not the core's and not the legacy ESAD timeline's: the
     * Safe separation timer's window — this device's arm delay — which the
     * bench factor below shortens for scripted runs. */
    .safe_separation_duration_usec = 30000000,
    /* The truth: this image is what a drone sees, so nothing is compressed.
     * A bench run scales the arm delay by lowering this one field. */
    .bench_time_scale = 1.0f,
    /* The fault row of the payload table. Off by default: an image for a drone
     * has no injected misbehaviour, and the bench picks a class and a seed.
     * The timings are the payload's own bench data — a fault lands between five
     * and twenty seconds after the payload is armed or the last one cleared,
     * and a self-clearing fault holds for five seconds before expiring on its
     * own timer. */
    .fault_profile = PM_FAULT_PROFILE_OFF,
    .fault_gap_min_usec = 5000000,
    .fault_gap_max_usec = 20000000,
    .fault_clear_hold_usec = 5000000,
    /* The Bench link's capacity numbers for this row (see the field
     * comment in payload_manager.h): a 200 frame/s periodic budget and a
     * wildcard inventory of 4 records per type; the reserve is what the
     * budget leaves over, so it is not a configured number. */
    .bench_link_periodic_budget_fps = 200,
    .bench_link_max_wildcard_inventory = 4,
    .bench_link_reply_window_usec = 2000000,
    .function_count = 2,
    .functions = {
        {
            .function_id = 1,
            .function_type = PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_SINGLE,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM |
                                PAYLOAD_CAPABILITY_FLAGS_ACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_RESET |
                                PAYLOAD_CAPABILITY_FLAGS_SELF_TEST |
                                PAYLOAD_CAPABILITY_FLAGS_RESOURCE |
                                PAYLOAD_CAPABILITY_FLAGS_INHIBIT |
                                PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT,
            .valid_for_msec = 1000,
            .function_label = "command-detonate",
            .private_type_key = "com.teensy-mavlink.command-detonate",
            .profile_id = "com.teensy-mavlink.bomb",
            .profile_version = 1,
            .profile_entries = bomb_profile_entries,
            .profile_entry_count =
                sizeof(bomb_profile_entries) / sizeof(bomb_profile_entries[0]),
            /* The device's own cancellation declaration: an answer to a cancel
             * is owed within 500 ms of receiving it, and the detonator answers
             * a stop request as the cancel is processed. § Cancellation puts
             * the number on the declaration ("the `cancelResponseMsec` that the
             * action, or the `genericOperations` entry, declares") and fixes no
             * value; 500 ms is the page's own worked example (*Cancel Not
             * Decided in Time*), which is also what the tests drive. */
            .cancel_response_usec = 500000,
            .cancel_decision_usec = 0,
        },
        {
            .function_id = 2,
            .function_type = PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_SINGLE,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM |
                                PAYLOAD_CAPABILITY_FLAGS_ACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_RESET |
                                PAYLOAD_CAPABILITY_FLAGS_SELF_TEST |
                                PAYLOAD_CAPABILITY_FLAGS_RESOURCE |
                                PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING |
                                PAYLOAD_CAPABILITY_FLAGS_INHIBIT |
                                PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT,
            .valid_for_msec = 1000,
            .function_label = "proximity",
            .private_type_key = "com.teensy-mavlink.proximity",
            /* The one Function on the shipped rows that acts on its own
             * account: the row already advertises SELF_ACTIVATING, and this is
             * the wait the simulated proximity sensor takes to detect the
             * target once the Function is armed, so the capability the row
             * advertises is something the wire shows rather than something a
             * Client has to take on trust. The same bench factor that
             * compresses the arm delay compresses it. */
            .self_activation_delay_usec = 5000000,
        },
    },
};

/* The firearm payload table: two cargo-dispensing multiple-use Modes —
 * semi-auto (one unit per Activation) and full-auto (a configured burst) —
 * both advertising the same capability set as the bomb's Functions and both
 * drawing on one shared magazine. No self-activating and no protective flag;
 * its own fault row and arm delay, not the bomb's. */
const struct pm_config pm_config_firearm = {
    .system_id = 2,
    .component_id = 190,
    .payload_id = 10,
    .payload_category = PAYLOAD_CATEGORY_EFFECTOR,
    .payload_label = "firearm",
    .resource_id = 1,
    .resource_capacity = 30, /* the magazine both Modes share */
    .resource_replenishment_epoch = 1,
    .safe_separation_duration_usec = 5000000,
    .bench_time_scale = 1.0f,
    .fault_profile = PM_FAULT_PROFILE_OFF,
    .fault_seed = 0,
    .fault_gap_min_usec = 4000000,
    .fault_gap_max_usec = 15000000,
    .fault_clear_hold_usec = 3000000,
    .bench_link_periodic_budget_fps = 200,
    .bench_link_max_wildcard_inventory = 4,
    .bench_link_reply_window_usec = 2000000,
    .function_count = 2,
    .functions = {
        {
            .function_id = 1,
            .function_type = PAYLOAD_FUNCTION_TYPE_CARGO_DISPENSING,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_MULTIPLE,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM |
                                PAYLOAD_CAPABILITY_FLAGS_ACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_RESET |
                                PAYLOAD_CAPABILITY_FLAGS_SELF_TEST |
                                PAYLOAD_CAPABILITY_FLAGS_RESOURCE |
                                PAYLOAD_CAPABILITY_FLAGS_INHIBIT |
                                PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT,
            .valid_for_msec = 1000,
            .function_label = "semi-auto",
            .profile_id = "com.teensy-mavlink.firearm",
            .profile_version = 1,
            .profile_entries = firearm_profile_entries,
            .profile_entry_count = sizeof(firearm_profile_entries) /
                                   sizeof(firearm_profile_entries[0]),
            .burst_size = 1,
        },
        {
            .function_id = 2,
            .function_type = PAYLOAD_FUNCTION_TYPE_CARGO_DISPENSING,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_MULTIPLE,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM |
                                PAYLOAD_CAPABILITY_FLAGS_ACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_RESET |
                                PAYLOAD_CAPABILITY_FLAGS_SELF_TEST |
                                PAYLOAD_CAPABILITY_FLAGS_RESOURCE |
                                PAYLOAD_CAPABILITY_FLAGS_INHIBIT |
                                PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT,
            .valid_for_msec = 1000,
            .function_label = "full-auto",
            .burst_size = 5,
        },
    },
};

/* The dropper payload table: one cargo-release multiple-use Function with its
 * own item count, the payload's marker light, which is this manager's
 * CONTINUOUS Function, and the payload's grab hook, which is this manager's
 * INDEFINITE Function. Its own fault row and arm delay. */
const struct pm_config pm_config_dropper = {
    .system_id = 2,
    .component_id = 190,
    .payload_id = 12,
    .payload_category = PAYLOAD_CATEGORY_DELIVERY,
    .payload_label = "dropper",
    .resource_id = 1,
    .resource_capacity = 8, /* the items to release */
    .resource_replenishment_epoch = 1,
    .safe_separation_duration_usec = 2000000,
    .bench_time_scale = 1.0f,
    .fault_profile = PM_FAULT_PROFILE_OFF,
    .fault_seed = 0,
    .fault_gap_min_usec = 6000000,
    .fault_gap_max_usec = 25000000,
    .fault_clear_hold_usec = 4000000,
    /* The Bench link numbers, narrowed on this row alone to put the capacity
     * answers on the wire. A budget of 6 fps still admits two 400 ms rules
     * (5 fps), so installing them streams normally; a third rule installed at
     * interval 0 restores this row's default stream instead of silencing
     * (§6), joins the schedule unchecked, and trips the budget — the next
     * tick suspends it with a `WARNING` STATUSTEXT, and removing one of the
     * 400 ms rules lets it resume with an `INFO` one. At the other rows'
     * 200 fps no install could ever show that path, because the install-time
     * check refuses what would not fit. */
    .bench_link_periodic_budget_fps = 6,
    /* Interval 0 restores a default, and on this row the default for
     * PAYLOAD_STATE is a real 2 fps stream: the half of the suspension
     * trigger the install-time check cannot see. Giving a Payload type a
     * default stream is a data change (§6); the bomb and firearm rows leave
     * every default zero, so restoring the default silences there. */
    .default_interval_usec = { [PM_STREAM_STATE] = 500000 },
    .bench_link_max_wildcard_inventory = 4,
    .bench_link_reply_window_usec = 2000000,
    .function_count = 3,
    .functions = {
        {
            .function_id = 1,
            .function_type = PAYLOAD_FUNCTION_TYPE_CARGO_RELEASE,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_MULTIPLE,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM |
                                PAYLOAD_CAPABILITY_FLAGS_ACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_RESET |
                                PAYLOAD_CAPABILITY_FLAGS_SELF_TEST |
                                PAYLOAD_CAPABILITY_FLAGS_RESOURCE |
                                PAYLOAD_CAPABILITY_FLAGS_INHIBIT |
                                PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT,
            .valid_for_msec = 1000,
            .function_label = "release",
            .profile_id = "com.teensy-mavlink.dropper",
            .profile_version = 1,
            .profile_entries = dropper_profile_entries,
            .profile_entry_count =
                sizeof(dropper_profile_entries) /
                sizeof(dropper_profile_entries[0]),
            .burst_size = 1,
        },
        {
            /* The marker light: the row's CONTINUOUS Function, lit until it is
             * switched off. § Operations' CONTINUOUS row answers its resource
             * column "Not used; stopped measurements do not show that the
             * function stopped", so it advertises no resource capability and
             * draws no Unit from the item pool the release Function spends —
             * a finite pool does not describe a thing that runs. It arms in its
             * own right (ADR-0004: a Function of its own with its own arming),
             * so lighting it neither arms nor disarms `release`.
             *
             * The two intervals below are the device's own timings and are read
             * as a start latency and a stop latency, not as the length of the
             * run: the lamp takes 2 s to strike and 1.5 s to go out. The run
             * itself has no length — it ends when a stop ends it. */
            .function_id = 2,
            .function_type = PAYLOAD_FUNCTION_TYPE_ILLUMINATION,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM |
                                PAYLOAD_CAPABILITY_FLAGS_ACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT,
            .valid_for_msec = 1000,
            .function_label = "marker-light",
            .activation_duration_usec = 2000000,
            .stop_duration_usec = 1500000,
        },
        {
            /* The grab hook: the row's INDEFINITE Function, a reusable grasp
             * that spends no Unit. § Operations' INDEFINITE row answers its
             * resource column "Not used", so it advertises no resource
             * capability and draws nothing from the item pool the release
             * Function spends; PAYLOAD_ACTIVATION_STATE says of COMPLETED
             * that "an INDEFINITE function therefore never reports
             * COMPLETED". The dialect's own CARGO_GRIPPER entry names this
             * pattern: "Use the INDEFINITE activation pattern because grasp
             * and release actions can normally be repeated without a
             * protocol-defined limit." It arms in its own right (ADR-0004),
             * so grabbing neither arms nor disarms `release`.
             *
             * The interval below is the device's own timing: the hook takes
             * 0.75 s to close and latch. Unlike the CONTINUOUS row, this
             * pattern reads activation_duration_usec as the length of the
             * action, not a start latency: the action ends, the run ends
             * with it, and the next request starts a whole new action. */
            .function_id = 3,
            .function_type = PAYLOAD_FUNCTION_TYPE_CARGO_GRIPPER,
            .activation_pattern = PAYLOAD_ACTIVATION_PATTERN_INDEFINITE,
            .capability_flags = PAYLOAD_CAPABILITY_FLAGS_ARM |
                                PAYLOAD_CAPABILITY_FLAGS_DISARM |
                                PAYLOAD_CAPABILITY_FLAGS_ACTIVATE |
                                PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE,
            .valid_for_msec = 1000,
            .function_label = "grapple",
            .activation_duration_usec = 750000,
        },
    },
};

#if PGM_BENCH
/* Defined with the seeded faults below: starts the fault timer from the
 * configured seed, so every Instance draws its own sequence from one number. */
static void pm_fault_state_init(struct payload_manager *pm);
#endif

/* Defined beside the state emitter below: records the cause of a lifecycle
 * change and starts the self-activation wait that change puts the Function
 * into, if any. The Instance restart below is one of its callers. */
static void pm_note_change(struct payload_manager *pm, uint8_t fn_index,
                           uint8_t source, uint8_t requester_sys,
                           uint8_t requester_comp, uint64_t now_usec);

/* Defined with the device-truth waits below: the row's own duration scaled by
 * the bench factor. The self-activation wait above is one of its callers. */
static uint64_t pm_scaled_duration_usec(const struct pm_config *cfg,
                                        uint32_t duration_usec);

/* Defined with the operation exchange below: emits one PAYLOAD_OPERATION_STATUS
 * from a record. The Instance restart above is one of its callers — it ends
 * the runs left in flight with FAILED and STALE_INSTANCE. */
static void emit_operation_status(const struct payload_manager *pm,
                                  const struct pm_operation_record *rec,
                                  uint8_t target_sys, uint8_t target_comp,
                                  uint64_t now_usec, uint64_t cancel_time_usec,
                                  uint8_t stage, uint16_t result,
                                  struct pm_emit *out);

/* Whether a Function can be armed at all. § Lifecycle Preconditions keys the
 * ACTIVATE precondition off exactly this ("on a function that can report
 * ARMED" | ARMED, "on a function that cannot report ARMED" | INACTIVE), and
 * PAYLOAD_ACTIVATION_STATE keys the resting state off it too ("Use DISARMED for
 * an armable function in its safe state", INACTIVE for "a non-armable function
 * that is waiting to operate"). Every Function on the shipped rows advertises
 * ARM, so this reads true for all of them today. */
static bool function_can_be_armed(const struct pm_function_config *fn)
{
    return (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_ARM) != 0;
}

/* The state a Function with no arming to hold rests in — the safe state of a
 * row that never has an ARMED to lose. */
static uint8_t resting_activation_state(const struct pm_function_config *fn)
{
    return function_can_be_armed(fn) ? PAYLOAD_ACTIVATION_STATE_DISARMED
                                     : PAYLOAD_ACTIVATION_STATE_INACTIVE;
}

/* Whether this Function may act right now without a further request — the one
 * question PAYLOAD_STATE.self_activation answers, and the one the
 * self-activation pass below acts on, so the field a Client reads and the
 * behaviour the manager performs cannot disagree about the answer.
 *
 * The capability comes first: a Function that does not advertise
 * SELF_ACTIVATING always reports DISABLED. Then the state, which
 * PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING's own entry pins down to exactly
 * two — "from ARMED, or from INACTIVE if it cannot be armed" — with
 * PAYLOAD_SELF_ACTIVATION's DISABLED entry confirming it from the other side:
 * the function does not act in its current state without a request, "for
 * example while it is DISARMED". Every other rung of the ladder is a state the
 * Function is already in or a state it waits in, not one it acts from.
 *
 * Then the row's say-so: a Function advertising the capability with no
 * detection wait is a device this simulation holds still, and reporting
 * ENABLED for it would promise a Client an act the manager never performs —
 * the very thing this behaviour exists to stop. */
static bool self_activation_may_act(const struct payload_manager *pm,
                                    uint8_t fn_index)
{
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    if (fn->self_activation_delay_usec == 0 ||
        (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING) == 0) {
        return false;
    }
    switch (pm->functions[fn_index].activation_state) {
    case PAYLOAD_ACTIVATION_STATE_ARMED:
        return function_can_be_armed(fn);
    case PAYLOAD_ACTIVATION_STATE_INACTIVE:
        return !function_can_be_armed(fn);
    default:
        return false;
    }
}

/* ---- Capability profile machinery (issue #36) ----
 *
 * The revision every Function's descriptor carries within one Instance
 * epoch: it starts at 1 and rises with each change to a description; the
 * shipped table is compile-time constant, so it stays 1 — the same number
 * PAYLOAD_INFO reports, and the number step 10 compares a PROFILE request's
 * descriptor_revision against. */
#define PM_DESCRIPTOR_REVISION 1U

/* The value a Function's writable profile property boots with, or 0 for a
 * Function with no writable property bound. */
static int32_t profile_initial_value(const struct pm_function_config *fn)
{
    for (uint8_t i = 0; i < fn->profile_entry_count; i++) {
        if (fn->profile_entries[i].item == PM_PROFILE_ITEM_INT_READ_WRITE) {
            return fn->profile_entries[i].initial;
        }
    }
    return 0;
}

void payload_manager_init(struct payload_manager *pm, const struct pm_config *cfg)
{
    memset(pm, 0, sizeof(*pm));
    pm->cfg = cfg;
    if (cfg->signing_enabled) {
        pm->signing.flags = MAVLINK_SIGNING_FLAG_SIGN_OUTGOING;
    }
    /* The library's channel state is per translation unit, and the pack
     * calls that sign live in this one: point this unit's channel at the
     * manager's signing state so outbound frames carry the signature. The
     * board points the parsing unit's channel at the same state. */
    mavlink_status_t *status = mavlink_get_channel_status(MAVLINK_COMM_0);
    status->signing = &pm->signing;
    status->signing_streams = &pm->signing_streams;
    for (uint8_t i = 0; i < cfg->function_count; i++) {
        /* Codeword enums: 0 means UNKNOWN, so the boot state must be written:
         * DISARMED for a Function that has an arming to hold, INACTIVE for one
         * that never has. */
        pm->functions[i].activation_state = resting_activation_state(&cfg->functions[i]);
        /* The writable profile property boots at the value the entry names:
         * Instance state, started fresh with the Instance (issue #36). */
        pm->functions[i].profile_value = profile_initial_value(&cfg->functions[i]);
    }
    /* The Instance epoch rises from the highest value the board's storage
     * ever held and is handed straight back to the board to persist, before
     * a single report leaves the seam: a restarted payload is never mistaken
     * for an older one, a power cycle included. The manager epoch snapshots
     * that value for this device boot; the Client sees it in
     * PAYLOAD_CATALOGUE_STATUS and knows its installed stream rules may be
     * gone. */
    pm->instance_epoch = cfg->persisted_instance_epoch + 1;
    if (cfg->persist_instance_epoch != NULL) {
        cfg->persist_instance_epoch(pm->instance_epoch);
    }
    pm->manager_epoch = pm->instance_epoch;
    /* The descriptor revision is per-Instance state: it starts at 1 within
     * each epoch, PAYLOAD_INFO reports it, and step 10 compares PROFILE
     * requests against it (issue #36). */
    pm->descriptor_revision = PM_DESCRIPTOR_REVISION;
    /* The pool starts full at the epoch the board reports for the loaded
     * store, scoped to the Instance epoch raised just above; a fresh store
     * is a fresh Replenishment epoch, never a refund. */
    pm->pool.remaining_count = cfg->resource_capacity;
    pm->pool.replenishment_epoch = cfg->resource_replenishment_epoch;
    /* The operator input starts driving the first Function; selection is local
     * and emits nothing, so moving it later never arms or disarms. */
    if (cfg->function_count > 0) {
        pm->selected_function_id = cfg->functions[0].function_id;
    }
#if PGM_BENCH
    /* The fault timer starts from the configured seed and arms on the first
     * tick, which is the first clock reading the core is given. */
    pm_fault_state_init(pm);
#endif
    /* A manager init is the component reboot the Events interface resets its
     * sequence on: the flag rides the next CURRENT_EVENT_SEQUENCE broadcast
     * so a Client that tracked the old numbers re-initialises instead of
     * reading the reset as a lost-event gap. */
    pm->event_reset_flag = true;
    /* The served documents are built last, once the manager epoch they
     * carry is settled. */
    build_catalogue_document(pm);
    build_general_metadata(pm);
    build_events_document(pm);
}

/* The signing timestamp rides the same monotonic clock the reports stamp:
 * every entry point reloads it from now_usec, but never moves it backwards —
 * mavlink_sign_packet increments it per signed packet, and a peer judges a
 * repeated wire timestamp a replay. */
static void pm_refresh_signing_clock(struct payload_manager *pm, uint64_t now_usec)
{
    if (now_usec > pm->signing.timestamp) {
        pm->signing.timestamp = now_usec;
    }
}

void payload_manager_restart_instance(struct payload_manager *pm,
                                      uint64_t now_usec, struct pm_emit *out)
{
    out->count = 0;
    pm_refresh_signing_clock(pm, now_usec);

    /* The cheap restart the configuration option selects: a new Instance
     * begins, so its epoch rises past every value seen and the board is
     * asked to persist it. The stream rules and the manager epoch stay —
     * that is what keeps a scripted run's schedule and log intact. */
    pm->instance_epoch++;
    /* The descriptor revision counts within the new epoch and starts at 1
     * there, like every report that re-anchors to the Instance (issue #36). */
    pm->descriptor_revision = PM_DESCRIPTOR_REVISION;
    if (pm->cfg->persist_instance_epoch != NULL) {
        pm->cfg->persist_instance_epoch(pm->instance_epoch);
    }

    /* A request the old Instance had accepted — held here as ACCEPTED,
     * EXECUTING or CANCELLING, not yet answered — ends with FAILED and
     * STALE_INSTANCE when the Instance goes away beneath it (§ Instance
     * Changes: "ends with
     * `FAILED` and `STALE_INSTANCE` when the payload was replaced or removed,
     * and is never carried out on the replacement"), on its own status key
     * and naming the replacement epoch, which instance_epoch already carries
     * after the rise above. The record is forgotten just below and the run's
     * timing state with it, so no later tick can complete it on the new
     * Instance. A request already at a final stage owes no answer. */
    for (uint8_t i = 0; i < PM_MAX_OPERATION_RECORDS; i++) {
        struct pm_operation_record *r = &pm->operation_records[i];
        if (!r->used) {
            continue;
        }
        if (r->stage != PAYLOAD_OPERATION_STAGE_ACCEPTED &&
            r->stage != PAYLOAD_OPERATION_STAGE_EXECUTING &&
            r->stage != PAYLOAD_OPERATION_STAGE_CANCELLING) {
            continue;
        }
        emit_operation_status(pm, r, r->target_system_id, r->target_component_id,
                              now_usec, 0, PAYLOAD_OPERATION_STAGE_FAILED,
                              PAYLOAD_OPERATION_RESULT_STALE_INSTANCE, out);
    }

    pm->next_operation_record = 0;
    memset(pm->operation_records, 0, sizeof(pm->operation_records));
    pm->next_released_key = 0;
    memset(pm->released_keys, 0, sizeof(pm->released_keys));
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        pm->functions[i].activation_state =
            resting_activation_state(&pm->cfg->functions[i]);
        pm->functions[i].report_sequence = 0;
        /* The writable profile property boots with the new Instance too: its
         * written value belonged to the Instance that just went away. */
        pm->functions[i].profile_value =
            profile_initial_value(&pm->cfg->functions[i]);
        /* The renewal duty and the Activation run are per-Instance state
         * too: the new Instance boots quiet the way a fresh boot does, with
         * no tail carried over and no run left in flight. Startup reports
         * belong to the renewal duty, and a Function that never went live
         * has no duty — so a restarted Instance renews nothing until its
         * first change. */
        pm->functions[i].resource_report_sequence = 0;
        pm->functions[i].renewal_pending = false;
        pm->functions[i].next_renewal_usec = 0;
        pm->functions[i].renewal_until_usec = 0;
        pm->functions[i].activating_since_usec = 0;
        pm->functions[i].activating_until_usec = 0;
        /* A stop the old Instance had put to the device goes with the run it
         * was waiting on too: the new Instance owes no completion for a run
         * that no longer exists, and boots at its resting state. */
        pm->functions[i].stop_pending = false;
        pm->functions[i].stop_due_usec = 0;
        pm->functions[i].stop_final_state = 0;
        /* A cancellation the old Instance had put to the device goes with the
         * run it was waiting on: the new Instance owes no CANCELLING or
         * CANCELLED for a run that no longer exists. */
        pm->functions[i].cancel_pending = false;
        pm->functions[i].cancel_bound_answered = false;
        pm->functions[i].cancel_cancelling_reported = false;
        /* Booting disarmed is this Instance's own start, not the last
         * request's doing: the cause the previous Instance left behind does
         * not cross the epoch change, and the first report of the new
         * Instance names POLICY with the change requester pair 0. */
        pm->functions[i].self_due_usec = 0;
        pm_note_change(pm, i, PAYLOAD_CHANGE_SOURCE_POLICY, 0, 0, now_usec);
    }
    /* The pool is scoped to the payload and its instance epoch: the new
     * Instance draws on a fresh pool at the Replenishment epoch the board
     * reports for the loaded store, exactly as at init. */
    pm->pool.remaining_count = pm->cfg->resource_capacity;
    pm->pool.replenishment_epoch = pm->cfg->resource_replenishment_epoch;
    /* The inhibit records are Instance state too: none has been raised yet,
     * the board re-observes the link on its own schedule, the countdown
     * restarts with the first Activation of the new Instance, and the fault
     * the seeded timer expresses goes back to nominal — this is exactly the
     * restart a Fail-safe waits for. The zeroing closes each record's Renewal
     * duty with it, so a new Instance renews no record until its first raise. */
    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
        memset(&pm->inhibits[i], 0, sizeof(pm->inhibits[i]));
    }
    pm->measurement_report_sequence = 0;
    /* The Events sequence and its retransmit buffer are not zeroed: the
     * sequence belongs to the sending component (§ Events), and an
     * instance-only restart is not that component's reboot — only a
     * manager init resets it and raises the reset flag (issue #33). */
#if PGM_BENCH
    /* The new Instance draws its own fault sequence from the same configured
     * seed rather than carrying the old one's half-drawn number. */
    pm_fault_state_init(pm);
#endif
}

/* ---- Stub for a later ticket ----
 * Activation state: every Function boots DISARMED; the activation ticket
 * moves it along the ladder beyond the arming exchange. Epochs are no
 * longer stubbed: the core raises the instance epoch from the value the
 * board persisted and asks the board to keep it (see init above). */

/* Ladder rank for the heartbeat mirror: position along the activation
 * lifecycle, stated because the codewords do not rise with it (ACTIVE is 90
 * while INACTIVE is 102 and DEACTIVATING is 105, so a numeric maximum is not
 * a ladder order). Resting and returning states rank below the transitions
 * that aim past them: inactive is the waiting-to-operate rest of a
 * non-armable Function, deactivating is the way back down from active, and
 * completed tops the ladder. UNKNOWN and an unrecognised value rank lowest,
 * below disarmed, so a reported state always beats one that is not known. */
static uint8_t activation_state_ladder_rank(uint8_t activation_state)
{
    switch (activation_state) {
    case PAYLOAD_ACTIVATION_STATE_DISARMED:     return 1;
    case PAYLOAD_ACTIVATION_STATE_ARMING:       return 2;
    case PAYLOAD_ACTIVATION_STATE_ARMED:        return 3;
    case PAYLOAD_ACTIVATION_STATE_INACTIVE:     return 4;
    case PAYLOAD_ACTIVATION_STATE_DEACTIVATING: return 5;
    case PAYLOAD_ACTIVATION_STATE_ACTIVATING:   return 6;
    case PAYLOAD_ACTIVATION_STATE_ACTIVE:       return 7;
    case PAYLOAD_ACTIVATION_STATE_COMPLETED:    return 8;
    default:                                    return 0;
    }
}

/* custom_mode mirrors the most advanced activation state across the
 * Functions, ranked by ladder position and not by codeword number. A
 * convenience for a generic ground station, not an authority. The board's
 * led follows this one rule through the same call. */
uint8_t payload_manager_most_advanced_activation_state(const struct payload_manager *pm)
{
    uint8_t advanced = PAYLOAD_ACTIVATION_STATE_DISARMED;
    uint8_t best_rank = activation_state_ladder_rank(advanced);
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        uint8_t state = pm->functions[i].activation_state;
        uint8_t rank = activation_state_ladder_rank(state);
        if (rank > best_rank) {
            advanced = state;
            best_rank = rank;
        }
    }
    return advanced;
}

static void emit_heartbeat(const struct payload_manager *pm, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    mavlink_msg_heartbeat_pack(pm->cfg->system_id, pm->cfg->component_id,
                                &out->msgs[out->count++],
                                MAV_TYPE_GENERIC, MAV_AUTOPILOT_INVALID,
                                0,
                                payload_manager_most_advanced_activation_state(pm),
                                MAV_STATE_ACTIVE);
}

static void copy_label(char *dst, size_t dst_len, const char *src)
{
    size_t i = 0;
    for (; src[i] != '\0' && i + 1 < dst_len; i++) {
        dst[i] = src[i];
    }
    for (; i < dst_len; i++) {
        dst[i] = '\0';
    }
}

/* The validity period a Function's reports carry, read from the row. The
 * report field "must not be 0" (military.xml), so a row that leaves the
 * field at its C initialiser reads as the smallest value the field allows
 * rather than as no validity: its reports stay showable as current, and
 * both halves of the Renewal duty derive their cadence from this same
 * floored datum, so they cannot disagree about one row. */
#define PM_VALID_FOR_MIN_MSEC 1u

static uint32_t function_valid_for_msec(const struct pm_function_config *fn)
{
    return fn->valid_for_msec == 0 ? PM_VALID_FOR_MIN_MSEC : fn->valid_for_msec;
}

/* The leading fields every report re-stamps: observation time, instance
 * epoch, the identifiers naming what is reported, the originating system and
 * component, and the instance-monotonic time basis. The record emitters add
 * a sequence number and a validity period on top, which the header fill
 * stamps in the same one place. PAYLOAD_CATALOGUE_STATUS reports the
 * manager, not a Function, so it fills its own shape by hand. */
#define PM_FILL_REPORT_IDENTITY(r, pm, fn, now_usec) \
    do { \
        (r)->observation_time_usec = (now_usec); \
        (r)->instance_epoch = (pm)->instance_epoch; \
        (r)->payload_id = (pm)->cfg->payload_id; \
        (r)->function_id = (fn)->function_id; \
        (r)->original_system_id = (pm)->cfg->system_id; \
        (r)->original_component_id = (pm)->cfg->component_id; \
        (r)->time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC; \
    } while (0)

#define PM_FILL_REPORT_HEADER(r, pm, fn, seq, now_usec) \
    do { \
        PM_FILL_REPORT_IDENTITY((r), (pm), (fn), (now_usec)); \
        (r)->report_sequence = (seq); \
        (r)->valid_for_msec = function_valid_for_msec(fn); \
    } while (0)

static void emit_payload_info(const struct payload_manager *pm, uint8_t fn_index,
                              uint64_t now_usec, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    mavlink_payload_info_t info;
    memset(&info, 0, sizeof(info));
    PM_FILL_REPORT_IDENTITY(&info, pm, fn, now_usec);
    info.descriptor_revision = pm->descriptor_revision;
    info.capability_flags = fn->capability_flags;
    info.function_type = fn->function_type;
    info.payload_category = pm->cfg->payload_category;
    info.activation_pattern = fn->activation_pattern;
    copy_label(info.payload_label, MAVLINK_MSG_PAYLOAD_INFO_FIELD_PAYLOAD_LABEL_LEN,
               pm->cfg->payload_label);
    copy_label(info.function_label, MAVLINK_MSG_PAYLOAD_INFO_FIELD_FUNCTION_LABEL_LEN,
               fn->function_label);
    mavlink_msg_payload_info_encode(pm->cfg->system_id, pm->cfg->component_id,
                                    &out->msgs[out->count++], &info);
}

/* A selector of 0 selects every payload or Function, matching the reports'
 * rule that 0 means unspecified. */
static bool selector_matches(uint16_t selector, uint16_t id)
{
    return selector == 0 || selector == id;
}

/* Whether one selector tuple selects one resolved record, the matching the
 * schedule resolves by and the capacity computation charges by alike: a
 * resolved id of 0 names a record with no dimension at that level (the
 * catalogue status has no Function and no record), which every selector at
 * that level selects. */
static bool tuple_selects_record(const struct pm_selector_tuple *sel,
                                 uint32_t message_id, uint16_t payload_id,
                                 uint16_t function_id, uint16_t record_id)
{
    return sel->message_id == message_id &&
           selector_matches(sel->payload_selector, payload_id) &&
           (function_id == 0 || selector_matches(sel->function_selector, function_id)) &&
           (record_id == 0 || selector_matches(sel->record_selector, record_id));
}

/* The rule-table identity: one rule is its message id plus the complete
 * selector tuple (Querying and Streaming Reports). */
static bool tuple_same_rule(const struct pm_selector_tuple *a,
                            const struct pm_selector_tuple *b)
{
    return a->message_id == b->message_id &&
           a->payload_selector == b->payload_selector &&
           a->function_selector == b->function_selector &&
           a->record_selector == b->record_selector;
}

/* ---- Which rule schedules one record ----
 *
 * "Where several rules match one record, the shortest interval wins, and the
 * record has one schedule" (Querying and Streaming Reports). The rule table
 * stays the install surface with its identity semantics; scheduling resolves
 * per record at emission, so overlapping rules — a wildcard plus a
 * single-Function rule, say — give each record one stream at the shortest
 * matching interval rather than one copy per matching rule. */

static uint32_t rule_interval_usec(const struct payload_manager *pm,
                                   const struct pm_stream_rule *rule);

/* The rule that schedules one resolved record: the shortest effective
 * interval among the rules that match it. A rule restored to the payload
 * type's default of 0 schedules nothing and never wins. Ties break by table
 * order: the first match wins and an equal shadowed behind it answers to it
 * until the winner goes. A resolved id of 0 names a payload-level record
 * with no Function or record dimension (the catalogue status), which every
 * selector at that level selects: there is nothing there for the selector
 * to narrow. */
static const struct pm_stream_rule *record_scheduling_rule(
    const struct payload_manager *pm, uint32_t message_id,
    uint16_t function_id, uint16_t record_id)
{
    const struct pm_stream_rule *winner = NULL;
    uint32_t winner_interval_usec = 0;

    for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
        const struct pm_stream_rule *rule = &pm->rules[i];
        if (!rule->in_use || rule->suspended) {
            continue; /* a suspended rule schedules nothing until it resumes */
        }
        if (!tuple_selects_record(&rule->sel, message_id, pm->cfg->payload_id,
                                  function_id, record_id)) {
            continue;
        }
        uint32_t interval = rule_interval_usec(pm, rule);
        if (interval == 0) {
            continue; /* unsolicited default: no schedule to win with */
        }
        if (winner == NULL || interval < winner_interval_usec) {
            winner = rule;
            winner_interval_usec = interval;
        }
    }
    return winner;
}

/* Whether the rule the scheduled pass is visiting now is the one that
 * schedules this record. Outside a scheduled pass — a one-shot pull or a
 * change report — there is no schedule to resolve and every matched record
 * is emitted. */
static bool pass_rule_schedules_record(const struct payload_manager *pm,
                                       uint16_t function_id,
                                       uint16_t record_id)
{
    if (pm->pass_rule == NULL) {
        return true;
    }
    return record_scheduling_rule(pm, pm->pass_rule->sel.message_id,
                                  function_id, record_id) == pm->pass_rule;
}

/* ---- The renewal duty ----
 *
 * A Function in a live state keeps refreshing its state report so a client
 * never shows a stale one, at no more than half the validity period the
 * report itself carries. Renewals come from the safety reserve: they are not
 * stream rules and do not consult the rule table. Compare only against
 * PAYLOAD_ACTIVATION_STATE enumerators — the codewords collide across enums. */
static bool activation_state_is_live(uint8_t activation_state)
{
    switch (activation_state) {
    case PAYLOAD_ACTIVATION_STATE_ARMING:
    case PAYLOAD_ACTIVATION_STATE_ARMED:
    case PAYLOAD_ACTIVATION_STATE_ACTIVATING:
    case PAYLOAD_ACTIVATION_STATE_ACTIVE:
    case PAYLOAD_ACTIVATION_STATE_DEACTIVATING:
        return true;
    default:
        return false;
    }
}

#if PGM_BENCH
/* A fault the payload's own seeded checks raised, as opposed to an inhibition
 * the payload is merely holding: it moves the health and availability axes. */
static bool pm_fault_active(const struct pm_fault_state *fault)
{
    return fault->active;
}
#endif

/* Half the validity period this Function's reports carry; a state report
 * carries the configured valid_for_msec, so the cadence is derived from the
 * same datum the client ages the report against. */
static uint64_t renewal_interval_usec(const struct pm_function_config *fn)
{
    return (uint64_t)function_valid_for_msec(fn) * 1000ULL / 2ULL;
}

/* How long a Function that left the live condition keeps renewing the new
 * state, so a client briefly out of step still catches it. */
#define PM_RENEWAL_TAIL_VALIDITY_PERIODS 3

/* Whether the renewal duty for this Function has an end at all.
 * § Report Renewal and Display lists the conditions the manager keeps a
 * function's PAYLOAD_STATE current through; the tail applies only once the
 * function "leaves these conditions", and a Function advertising
 * SELF_ACTIVATING never leaves one of them — "it advertises SELF_ACTIVATING,
 * in any state". So the live rungs keep the duty running for everyone, and the
 * advertised capability keeps it running in the states that are not live,
 * DISARMED and COMPLETED included, because a Client can never tell when that
 * Function means to act on its own and a stale report of it is no use at all.
 * The tail still ends the duty for a Function without the capability. */
static bool renewal_duty_is_open(const struct pm_function_config *fn,
                                 uint8_t activation_state)
{
    return activation_state_is_live(activation_state) ||
           (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING) != 0;
}

/* Any state change re-anchors the renewal duty at the moment of the change:
 * indefinitely while the new state is live or the Function advertises
 * self-activation, for the tail window after it. */
static void renewal_on_change(struct payload_manager *pm, uint8_t fn_index,
                              uint64_t now_usec)
{
    struct pm_function_state *st = &pm->functions[fn_index];
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    uint64_t valid_for_usec = (uint64_t)function_valid_for_msec(fn) * 1000ULL;
    st->renewal_pending = true;
    st->next_renewal_usec = now_usec + renewal_interval_usec(fn);
    st->renewal_until_usec = renewal_duty_is_open(fn, st->activation_state)
        ? UINT64_MAX
        : now_usec + PM_RENEWAL_TAIL_VALIDITY_PERIODS * valid_for_usec;
}

/* Record what moved a Function onto its new lifecycle state, so every report
 * of that state — the change-driven one, its renewals and a pull — names the
 * same cause. § Operations: "PAYLOAD_STATE carries change_source and the
 * requester of the most recent lifecycle change". A source with no requester
 * behind it — the manager's own policy, the Function itself — carries the
 * pair 0, as the change requester fields require; only a request names one.
 * Every transition site calls this, and nothing else writes the fields, so
 * they can never describe a change older than the state being reported.
 *
 * The same moment starts the self-activation wait, because it is the same
 * moment the Function arrives at a state it may or may not act from: the wait
 * runs from the change, not from the tick the manager next looks, so the board's
 * poll rate cannot shift when a Function acts on its own account. A Function
 * that arrives at a state it cannot act from gets no wait at all. */
static void pm_note_change(struct payload_manager *pm, uint8_t fn_index,
                           uint8_t source, uint8_t requester_sys,
                           uint8_t requester_comp, uint64_t now_usec)
{
    struct pm_function_state *st = &pm->functions[fn_index];
    st->change_source = source;
    st->change_requester_system_id = requester_sys;
    st->change_requester_component_id = requester_comp;
    st->self_due_usec =
        self_activation_may_act(pm, fn_index)
            ? now_usec + pm_scaled_duration_usec(
                             pm->cfg,
                             pm->cfg->functions[fn_index].self_activation_delay_usec)
            : 0;
}

static void emit_payload_state(struct payload_manager *pm, uint8_t fn_index,
                               uint64_t now_usec, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    struct pm_function_state *st = &pm->functions[fn_index];
    mavlink_payload_state_t state;
    memset(&state, 0, sizeof(state));
    PM_FILL_REPORT_HEADER(&state, pm, fn, ++st->report_sequence, now_usec);
#if PGM_BENCH
    state.availability = pm_fault_active(&pm->fault_state)
                             ? PAYLOAD_AVAILABILITY_UNAVAILABLE
                             : PAYLOAD_AVAILABILITY_AVAILABLE;
#else
    state.availability = PAYLOAD_AVAILABILITY_AVAILABLE;
#endif
    state.activation_state = st->activation_state;
    /* The cause travels with the state it caused, so a renewal or a pull of a
     * state the manager has not moved since repeats that cause rather than
     * reporting a fresh one (§ Report Renewal and Display). */
    state.change_source = st->change_source;
    state.change_requester_system_id = st->change_requester_system_id;
    state.change_requester_component_id = st->change_requester_component_id;
    /* The health axis reads the payload's own fault: DEGRADED while a fault
     * that will clear itself holds, FAULT while a Fail-safe holds, NOMINAL in
     * service. Inhibition on its own — the arm delay, link loss — leaves both
     * axes where they were; only a fault moves them. */
#if PGM_BENCH
    state.health = !pm_fault_active(&pm->fault_state)
                       ? PAYLOAD_HEALTH_NOMINAL
                       : (pm->fault_state.holds_until_restart
                              ? PAYLOAD_HEALTH_FAULT
                              : PAYLOAD_HEALTH_DEGRADED);
#else
    state.health = PAYLOAD_HEALTH_NOMINAL;
#endif
    state.data_quality = PAYLOAD_DATA_QUALITY_NOMINAL;
    /* The field reports where the Function stands, not what it advertises:
     * ENABLED only when an act can start from the state this report is for, so
     * a Client reads "it may act on its own from here" and not "this Function
     * has a flag". The capability
     * stays where it belongs, in PAYLOAD_INFO. § Operations: "PAYLOAD_STATE
     * .self_activation says whether it may activate without a further request
     * in its current state", and PAYLOAD_SELF_ACTIVATION's DISABLED entry
     * gives DISARMED as its own example of a state it may not. A renewal or a
     * pull repeats the reading of the state it is reporting, for the same
     * reason. */
    state.self_activation =
        self_activation_may_act(pm, fn_index)
            ? PAYLOAD_SELF_ACTIVATION_ENABLED
            : PAYLOAD_SELF_ACTIVATION_DISABLED;
    mavlink_msg_payload_state_encode(pm->cfg->system_id, pm->cfg->component_id,
                                     &out->msgs[out->count++], &state);
}

/* ---- The resource pool ----
 *
 * One payload-level pool, identified by the configuration's resource id and
 * scoped to the payload and its instance epoch — read here from the
 * persisted epoch the core now carries. Activations spend it: both Modes of
 * the bomb draw on the same single unit. A report is filed under one of the
 * Functions that advertise the resource capability and never under function
 * id zero, because zero means unknown in a report rather than payload-level;
 * a client that sees the repeated report deduplicates on resource id.
 * Exhaustion shows as EXHAUSTED with a zero remaining count, and only a
 * changed replenishment epoch — a Replenishment — refills it.
 */
static bool function_advertises_resource(const struct pm_function_config *fn)
{
    return (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) != 0;
}

static void emit_payload_resource(struct payload_manager *pm, uint8_t fn_index,
                                  uint64_t now_usec, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    struct pm_function_state *st = &pm->functions[fn_index];
    mavlink_payload_resource_t r;
    memset(&r, 0, sizeof(r));
    PM_FILL_REPORT_HEADER(&r, pm, fn, ++st->resource_report_sequence, now_usec);
    r.replenishment_epoch = pm->pool.replenishment_epoch;
    r.remaining_count = pm->pool.remaining_count;
    r.capacity = pm->cfg->resource_capacity;
    r.resource_id = pm->cfg->resource_id;
    r.resource_state = pm->pool.remaining_count == 0
                           ? PAYLOAD_RESOURCE_STATE_EXHAUSTED
                           : PAYLOAD_RESOURCE_STATE_AVAILABLE;
    mavlink_msg_payload_resource_encode(pm->cfg->system_id, pm->cfg->component_id,
                                        &out->msgs[out->count++], &r);
}

/* A changed replenishment epoch in the configuration is a Replenishment:
 * the pool refills and completed Functions, which leave completion only
 * when the resource is replenished, return to their safe state. Neither a
 * reset nor a state change reaches this path, so neither replenishes. The
 * refresh itself emits nothing; lifting a Function to DISARMED is a state
 * change, so it re-anchors the renewal duty, which puts the new state on
 * the wire — the change-reporting half of the renewal ticket's share. */
static void pm_refresh_replenishment(struct payload_manager *pm, uint64_t now_usec)
{
    if (pm->cfg->resource_replenishment_epoch == pm->pool.replenishment_epoch) {
        return;
    }
    pm->pool.replenishment_epoch = pm->cfg->resource_replenishment_epoch;
    pm->pool.remaining_count = pm->cfg->resource_capacity;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (pm->functions[i].activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED) {
            pm->functions[i].activation_state = PAYLOAD_ACTIVATION_STATE_DISARMED;
            /* The lift is the manager's own act on the epoch the board
             * reports, not some request's: POLICY with the change requester
             * pair 0, so the spent Function's report does not carry the
             * requester of whichever request last happened to arrive. */
            pm_note_change(pm, i, PAYLOAD_CHANGE_SOURCE_POLICY, 0, 0, now_usec);
            renewal_on_change(pm, i, now_usec);
        }
    }
}

/* ---- The inhibit records and the Safe separation timer ----
 *
 * Two named records, identified by the stable ids the interface contract
 * names because the catalogue is absent: the safe separation timer (1) and
 * link loss (2). Both are payload-level conditions filed under every
 * Function that advertises the inhibit capability — never under function id
 * zero, which means unknown in a report — and the Client deduplicates on
 * inhibit_id, exactly as it does on resource id for the one pool.
 *
 * Inhibition is its own axis: the arm-delay window and link loss are raised and
 * cleared without touching availability, health or data quality in a Function's
 * PAYLOAD_STATE. The fault is the exception by design — it is not merely
 * inhibited but unhealthy, so it is expressed across the axes together: health,
 * availability and its own record move as one and never disagree.
 *
 * Currency is by change, by rule and by renewal. Open and close emit a report
 * of their own, like any state change; an installed PAYLOAD_INHIBIT rule keeps
 * the record current at the interval the Client chose, and the Renewal duty
 * renews a raised record every half validity period whatever rules exist, so a
 * lost change report is recovered even with no rule installed. The linked
 * countdown measurement is different: the dialect sends a measurement value
 * only on request or on schedule, so it rides rules and one-shot pulls, never
 * a change or a renewal.
 *
 * A countdown reaching zero does not itself clear the inhibition. The
 * window closes on the first tick strictly later than its end, so a zero
 * reading still sits beside an ACTIVE record, and readiness comes only from
 * a current report showing CLEAR — each report carries its observation time
 * and validity, so the Client can age it: the Payload Manager is not the
 * only thing that knows how fresh a report is.
 */
static bool function_advertises_inhibit(const struct pm_function_config *fn)
{
    return (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_INHIBIT) != 0;
}

/* The descriptor table: one row per inhibit record, naming it with the
 * stable id and the reason the interface contract names. The record's state
 * lives in the manager under the matching enum pm_inhibit_index, so the
 * record itself, its reason and the emitters that walk all records read
 * this one table — a fourth record is an enum entry and a row here, not a
 * switch and a triple of ifs repeated in every emitter. Qualify reasons
 * against PAYLOAD_INHIBIT_REASON only — the codewords collide across
 * enums. */
struct pm_inhibit_descriptor {
    uint16_t inhibit_id;
    uint8_t reason; /* PAYLOAD_INHIBIT_REASON the record names */
};

static const struct pm_inhibit_descriptor
    pm_inhibit_descriptors[PM_INHIBIT_COUNT] = {
        [PM_INHIBIT_SAFE_SEPARATION] = {PM_INHIBIT_ID_SAFE_SEPARATION_TIMER,
                                        PAYLOAD_INHIBIT_REASON_LOCKOUT},
        [PM_INHIBIT_LINK_LOSS] = {PM_INHIBIT_ID_LINK_LOSS,
                                  PAYLOAD_INHIBIT_REASON_COMMUNICATION},
#if PGM_BENCH
        [PM_INHIBIT_FAULT] = {PM_INHIBIT_ID_FAULT,
                              PAYLOAD_INHIBIT_REASON_HEALTH},
#endif
    };

/* Which record a contract id names: the Safe separation timer answers an id
 * the table does not carry, as the lookup always has. */
static enum pm_inhibit_index inhibit_index_of(uint16_t inhibit_id)
{
    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
        if (pm_inhibit_descriptors[i].inhibit_id == inhibit_id) {
            return (enum pm_inhibit_index)i;
        }
    }
    return PM_INHIBIT_SAFE_SEPARATION;
}

static struct pm_inhibit_record *inhibit_record(struct payload_manager *pm,
                                                uint16_t inhibit_id)
{
    return &pm->inhibits[inhibit_index_of(inhibit_id)];
}

/* The category each record's reason names: the bench link for link loss, the
 * payload's own health for a fault, the arm delay for the safe separation
 * timer. */
static uint8_t inhibit_reason_for(uint16_t inhibit_id)
{
    return pm_inhibit_descriptors[inhibit_index_of(inhibit_id)].reason;
}

/* The record's state as reported: a Fail-safe says FAULT rather than ACTIVE,
 * which is the dialect's own way of telling a Client that this one holds until
 * the payload restarts rather than counting down. */
static uint8_t inhibit_state_of(const struct payload_manager *pm,
                                uint16_t inhibit_id,
                                const struct pm_inhibit_record *rec)
{
    if (!rec->active) {
        return PAYLOAD_INHIBIT_STATE_CLEAR;
    }
#if PGM_BENCH
    if (inhibit_id == PM_INHIBIT_ID_FAULT && pm->fault_state.holds_until_restart) {
        return PAYLOAD_INHIBIT_STATE_FAULT;
    }
#endif
    return PAYLOAD_INHIBIT_STATE_ACTIVE;
}

/* The safe separation window holds through its last microsecond: at the end
 * instant the countdown reads exactly 0 and arming is still refused. Only a
 * tick strictly later closes it. */
static bool safe_separation_holds(const struct payload_manager *pm,
                                  uint64_t now_usec)
{
    const struct pm_inhibit_record *sep =
        &pm->inhibits[PM_INHIBIT_SAFE_SEPARATION];
    return sep->raised && sep->active && now_usec <= sep->until_usec;
}

/* What refuses arming: a record's own state, not the raw clock. The safe
 * separation record stays ACTIVE until a tick closes it and reports CLEAR,
 * so a request refused between the window's end and that tick is refused
 * exactly as the Client's last report says. */
static bool pm_inhibit_holds(const struct payload_manager *pm)
{
    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
        if (pm->inhibits[i].active) {
            return true;
        }
    }
    return false;
}

/* The shortest validity period any copy of an inhibit record carries: the
 * record is filed under every Function that advertises the capability, and
 * each copy is stamped with that Function's valid_for_msec, so the copy with
 * the shortest window is the one that goes stale first and fixes the record's
 * renewal cadence. Zero when no Function files the record at all, which
 * leaves it with no renewal duty. */
static uint64_t inhibit_valid_for_usec(const struct payload_manager *pm)
{
    uint64_t shortest = 0;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        const struct pm_function_config *fn = &pm->cfg->functions[i];
        if (!function_advertises_inhibit(fn)) {
            continue;
        }
        uint64_t valid_for = (uint64_t)function_valid_for_msec(fn) * 1000ULL;
        if (shortest == 0 || valid_for < shortest) {
            shortest = valid_for;
        }
    }
    return shortest;
}

static void emit_inhibit_record(struct payload_manager *pm, uint8_t fn_index,
                                uint16_t inhibit_id, uint32_t report_sequence,
                                uint64_t now_usec, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    struct pm_inhibit_record *rec = inhibit_record(pm, inhibit_id);
    mavlink_payload_inhibit_t r;
    memset(&r, 0, sizeof(r));
    PM_FILL_REPORT_HEADER(&r, pm, fn, report_sequence, now_usec);
    r.inhibit_id = inhibit_id;
    if (inhibit_id == PM_INHIBIT_ID_SAFE_SEPARATION_TIMER &&
        safe_separation_holds(pm, now_usec)) {
        /* The countdown is only linked while it exists; a cleared timer has
         * nothing left to count down to. */
        r.measurement_id = PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING;
        r.measurement_role = PAYLOAD_INHIBIT_MEASUREMENT_ROLE_REMAINING_UNTIL_CLEAR;
    }
    /* This device owns the reason for both records: the timer it runs and
     * the link it observes. */
    r.reason_source_component_id = pm->cfg->component_id;
    r.inhibit_state = inhibit_state_of(pm, inhibit_id, rec);
    r.inhibit_reason = inhibit_reason_for(inhibit_id);
    mavlink_msg_payload_inhibit_encode(pm->cfg->system_id, pm->cfg->component_id,
                                       &out->msgs[out->count++], &r);
}

/* One fresh observation of one inhibit record, filed under every Function
 * the selector names that advertises the capability: the shape of a change
 * report (wildcard selector) and of a rule's or request's scheduled
 * observation alike. The copies share one report_sequence — the record has
 * one stream, and the Client deduplicates copies on inhibit_id and
 * report_sequence, as it does on resource id for the one pool. */
static void emit_inhibit_reports_filtered(struct payload_manager *pm,
                                          uint16_t inhibit_id,
                                          uint16_t function_selector,
                                          uint64_t now_usec, struct pm_emit *out)
{
    /* Decide whether anything will emit before consuming a report_sequence: a
     * rule shadowed on every Function the selector names (each record it
     * selects is scheduled by a shorter rule) puts no frame on the wire, and a
     * sequence number must not be spent by a report that never happened —
     * "report_sequence shows gaps within the scope its field defines" (§
     * Incomplete Exchanges), and every scheduled report "is a new observation,
     * with its own report_sequence" (§ Querying and Streaming Reports), so a
     * gap with no frame behind it reads to a Client as a lost report. */
    bool any = false;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (selector_matches(function_selector, pm->cfg->functions[i].function_id) &&
            function_advertises_inhibit(&pm->cfg->functions[i]) &&
            pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                       inhibit_id)) {
            any = true;
            break;
        }
    }
    if (!any) {
        return;
    }
    uint32_t report_sequence = ++inhibit_record(pm, inhibit_id)->report_sequence;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (!selector_matches(function_selector, pm->cfg->functions[i].function_id) ||
            !function_advertises_inhibit(&pm->cfg->functions[i]) ||
            !pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                        inhibit_id)) {
            continue;
        }
        emit_inhibit_record(pm, i, inhibit_id, report_sequence, now_usec, out);
    }
}

static void emit_inhibit_reports(struct payload_manager *pm, uint16_t inhibit_id,
                                 uint64_t now_usec, struct pm_emit *out)
{
    emit_inhibit_reports_filtered(pm, inhibit_id, 0, now_usec, out);

    /* A change is an observation of the record like any other: set its bit
     * beside the Renewal duty's, so a PAYLOAD_INHIBIT rule due on this same
     * tick takes this copy as its scheduled observation instead of putting
     * a second one on the wire (issue #45). */
    pm->reported_inhibit_mask |=
        (uint8_t)(1u << inhibit_index_of(inhibit_id));

    /* Every change to a record re-anchors its renewal duty, exactly as a
     * state change re-anchors its Function's: open while the record is held,
     * and for the same tail after it clears, so a Client that missed the
     * close report still catches the CLEAR and then gets quiet. A record no
     * Function files has no duty at all. */
    struct pm_inhibit_record *rec = inhibit_record(pm, inhibit_id);
    uint64_t valid_for_usec = inhibit_valid_for_usec(pm);
    rec->renewal_pending = valid_for_usec != 0;
    rec->next_renewal_usec = now_usec + valid_for_usec / 2ULL;
    rec->renewal_until_usec =
        rec->active ? UINT64_MAX
                    : now_usec + PM_RENEWAL_TAIL_VALIDITY_PERIODS * valid_for_usec;
}

/* One fresh observation of every record that has been raised this Instance and
 * matches the selectors — the shared shape of a scheduled pass and of a one-shot
 * pull. A record never raised is absent rather than reported as CLEAR, so a
 * Client learns nothing about a condition the payload never had. The walk
 * follows the descriptor table, so the records report in table order. Inside
 * a scheduled pass a record already sent this tick — by the Renewal duty or
 * by a change — is skipped, as §10 records for PAYLOAD_STATE; a one-shot pull
 * is not a pass and always gets its own observation. */
static void emit_raised_inhibit_reports(struct payload_manager *pm,
                                       uint16_t function_selector,
                                       uint16_t record_selector,
                                       uint64_t now_usec, struct pm_emit *out)
{
    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
        if (!pm->inhibits[i].raised ||
            !selector_matches(record_selector,
                              pm_inhibit_descriptors[i].inhibit_id)) {
            continue;
        }
        if (pm->pass_rule != NULL && ((pm->reported_inhibit_mask >> i) & 1u) != 0) {
            continue; /* a renewal or change already sent this record */
        }
        emit_inhibit_reports_filtered(pm,
                                      pm_inhibit_descriptors[i].inhibit_id,
                                      function_selector, now_usec, out);
    }
}

/* The countdown the safe separation timer links: remaining seconds until
 * the window's end, 0 at the end instant itself. It exists only while the
 * window holds — after the clear there is nothing left to count — and its
 * value goes out on request or on schedule, never as a change. */
static void emit_measurement_reports(struct payload_manager *pm,
                                     uint16_t function_selector,
                                     uint64_t now_usec, struct pm_emit *out)
{
    if (!safe_separation_holds(pm, now_usec)) {
        return;
    }
    /* As for the inhibit record: a shadowed pass over every advertising
     * Function emits nothing, and the measurement's shared report_sequence
     * must not advance for a report that never happened. */
    bool any = false;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        const struct pm_function_config *fn = &pm->cfg->functions[i];
        if (selector_matches(function_selector, fn->function_id) &&
            (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT) != 0 &&
            pass_rule_schedules_record(pm, fn->function_id,
                                       PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING)) {
            any = true;
            break;
        }
    }
    if (!any) {
        return;
    }
    uint32_t report_sequence = ++pm->measurement_report_sequence;
    float remaining_sec =
        (float)(pm->inhibits[PM_INHIBIT_SAFE_SEPARATION].until_usec - now_usec) /
        1000000.0f;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        const struct pm_function_config *fn = &pm->cfg->functions[i];
        if (!selector_matches(function_selector, fn->function_id) ||
            (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT) == 0 ||
            !pass_rule_schedules_record(pm, fn->function_id,
                                        PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING) ||
            out->count == PM_MAX_EMIT) {
            continue;
        }
        mavlink_payload_measurement_t m;
        memset(&m, 0, sizeof(m));
        PM_FILL_REPORT_HEADER(&m, pm, fn, report_sequence, now_usec);
        m.value = remaining_sec;
        m.measurement_id = PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING;
        m.measurement_kind = PAYLOAD_MEASUREMENT_KIND_DURATION_REMAINING_S;
        m.measurement_validity = PAYLOAD_MEASUREMENT_VALIDITY_VALID;
        m.health = PAYLOAD_HEALTH_NOMINAL;
        mavlink_msg_payload_measurement_encode(pm->cfg->system_id,
                                               pm->cfg->component_id,
                                               &out->msgs[out->count++], &m);
    }
}

/* The bench factor on a device-truth wait. 1.0 shows the truth; 0 is read as
 * 1.0 rather than as no wait at all, so a table written before the field
 * existed still shows the device. A duration of 0 stays 0: that is this payload
 * type saying it opens no window, not a duration to shorten. */
static uint64_t pm_scaled_duration_usec(const struct pm_config *cfg,
                                        uint32_t duration_usec)
{
#if PGM_BENCH
    if (duration_usec == 0) {
        return 0;
    }
    float scale = cfg->bench_time_scale;
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    double scaled = (double)duration_usec * (double)scale;
    return scaled < 1.0 ? 1ULL : (uint64_t)scaled;
#else
    (void)cfg;
    return duration_usec; /* device truth: no bench factor is compiled in */
#endif
}

/* The Activation is the separation: an accepted Activation opens the window
 * for the payload. The record's ACTIVE report goes out with the other
 * change reports, after the answer to the request. */
static bool open_safe_separation(struct payload_manager *pm, uint64_t now_usec)
{
    if (pm->cfg->safe_separation_duration_usec == 0) {
        return false; /* this payload type opens no window */
    }
    struct pm_inhibit_record *sep = &pm->inhibits[PM_INHIBIT_SAFE_SEPARATION];
    sep->raised = true;
    sep->active = true;
    sep->until_usec =
        now_usec + pm_scaled_duration_usec(pm->cfg,
                                          pm->cfg->safe_separation_duration_usec);
    return true;
}

/* The window closes on the first tick strictly later than its end: the
 * closing is a change, and until this moment — however the countdown has
 * read — the record still says ACTIVE. */
static void close_safe_separation(struct payload_manager *pm, uint64_t now_usec,
                                  struct pm_emit *out)
{
    struct pm_inhibit_record *sep = &pm->inhibits[PM_INHIBIT_SAFE_SEPARATION];
    if (sep->raised && sep->active && now_usec > sep->until_usec) {
        sep->active = false;
        emit_inhibit_reports(pm, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, now_usec, out);
    }
}

void payload_manager_report_link(struct payload_manager *pm, bool down,
                                 uint64_t now_usec, struct pm_emit *out)
{
    out->count = 0;
    pm_refresh_signing_clock(pm, now_usec);
    struct pm_inhibit_record *link = &pm->inhibits[PM_INHIBIT_LINK_LOSS];
    if (link->active == down) {
        return; /* the state already recorded: nothing changed to report */
    }
    link->raised = true;
    link->active = down;
    emit_inhibit_reports(pm, PM_INHIBIT_ID_LINK_LOSS, now_usec, out);
}

#if PGM_BENCH
/* ---- The seeded faults ----
 *
 * The simulated payload misbehaves on a timer the configuration seeds. The
 * generator is the core's own and is stepped only through the seam, so the
 * core never calls a random source of its own and a run replays from three
 * things alone: the seed, the injected clock sequence and the inbound traffic.
 *
 * Two classes. A self-clearing fault holds for its configured time and then
 * expires on its own timer, returning the payload to service untouched. A
 * Fail-safe holds until the payload is restarted, refusing operations while it
 * holds, and asks the board for the reboot that clears it.
 *
 * A fault is expressed across the state axes together — health, availability
 * and its own inhibit record — so a client reading any one of them gets the
 * same story. The record is payload-level and filed per advertising Function
 * like the other two, and currency is by change, by rule and by renewal
 * exactly as theirs.
 */

/* xorshift32: deterministic arithmetic on the one state word, seeded from
 * configuration. A seed of 0 would pin the state at 0 forever, so the absent
 * seed gets a fixed nonzero start rather than a random one. */
#define PM_FAULT_SEED_UNSET 0x9e3779b9u

static void pm_fault_state_init(struct payload_manager *pm)
{
    memset(&pm->fault_state, 0, sizeof(pm->fault_state));
    pm->fault_state.rng_state = pm->cfg->fault_seed != 0
                                    ? pm->cfg->fault_seed
                                    : PM_FAULT_SEED_UNSET;
}

static uint32_t pm_fault_draw(struct payload_manager *pm)
{
    uint32_t x = pm->fault_state.rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    pm->fault_state.rng_state = x;
    return x;
}

/* The next strike lands a uniform draw into the configured closed gap range
 * after the payload became armed or a fault cleared. max equal to min is a
 * fixed delay, which is how a scripted run wants its single fault. */
static uint64_t pm_fault_draw_gap_usec(struct payload_manager *pm)
{
    uint32_t min = pm->cfg->fault_gap_min_usec;
    uint32_t span = pm->cfg->fault_gap_max_usec > min
                        ? pm->cfg->fault_gap_max_usec - min
                        : 0u;
    return (uint64_t)min + (uint64_t)(pm_fault_draw(pm) % (span + 1u));
}

/* Which class the next strike is: a Fail-safe, or a self-clearing fault that
 * expires on its timer. The both-classes profile alternates, self-clearing
 * first, so one log shows a Client recover from one and fail again on the
 * next. Nothing follows a Fail-safe but a restart. */
static bool pm_fault_strike_is_fail_safe(const struct payload_manager *pm)
{
    switch (pm->cfg->fault_profile) {
    case PM_FAULT_PROFILE_FAIL_SAFE:
        return true;
    case PM_FAULT_PROFILE_BOTH_IN_ONE_LOG:
        return pm->fault_state.strikes > 0;
    default:
        return false;
    }
}

/* A fault landing or clearing is a change on every Function's health and
 * availability axes, so it goes out as one state report per Function beside
 * the record's own report. The change re-anchors each Function's renewal duty
 * the way any other change does, which carries the new reading onward. */
static uint8_t emit_fault_change(struct payload_manager *pm, uint64_t now_usec,
                                 struct pm_emit *out)
{
    uint8_t reported_mask = 0;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        emit_payload_state(pm, i, now_usec, out);
        renewal_on_change(pm, i, now_usec);
        reported_mask |= (uint8_t)(1u << i);
    }
    emit_inhibit_reports(pm, PM_INHIBIT_ID_FAULT, now_usec, out);
    return reported_mask;
}

static uint8_t pm_run_faults(struct payload_manager *pm, uint64_t now_usec,
                             struct pm_emit *out)
{
    struct pm_inhibit_record *fault_rec = &pm->inhibits[PM_INHIBIT_FAULT];

    if (pm->cfg->fault_profile == PM_FAULT_PROFILE_OFF) {
        return 0;
    }

    if (pm->fault_state.active) {
        /* A Fail-safe holds until the payload is restarted; a self-clearing
         * fault holds through its configured time and no longer. */
        if (pm->fault_state.holds_until_restart ||
            now_usec < pm->fault_state.clears_at_usec) {
            return 0;
        }
        pm->fault_state.active = false;
        pm->fault_state.holds_until_restart = false;
        fault_rec->active = false;
        uint8_t reported_mask = emit_fault_change(pm, now_usec, out);
        /* The seeded fault is a payload-level condition, and the only
         * profile bound is the first Function's: its events are sent under
         * that Function's identity, as the record's own reports are filed
         * under the Functions that advertise it (issue #33). */
        emit_bound_event(pm, 0, PM_EVENT_SUB_FAULT_CLEARED,
                         PM_EVENT_LOGS_NOTICE, now_usec, out);
        /* Back in service: the seeded timer runs again for the next surprise. */
        pm->fault_state.next_strike_usec =
            now_usec + pm_fault_draw_gap_usec(pm);
        return reported_mask;
    }

    /* The timer arms on the first tick this Instance is given, so the strike
     * is a delay from the clock the caller supplies rather than an absolute
     * instant the core would have to guess at init, which takes no clock. */
    if (pm->fault_state.next_strike_usec == 0) {
        pm->fault_state.next_strike_usec =
            now_usec + pm_fault_draw_gap_usec(pm);
        return 0;
    }
    if (now_usec < pm->fault_state.next_strike_usec) {
        return 0;
    }

    /* The class is decided from the strikes before this one, so the
     * both-classes profile really does start with the self-clearing fault. */
    bool fail_safe = pm_fault_strike_is_fail_safe(pm);
    pm->fault_state.strikes++;
    pm->fault_state.active = true;
    pm->fault_state.raised_at_usec = now_usec;
    pm->fault_state.holds_until_restart = fail_safe;
    if (pm->fault_state.holds_until_restart) {
        /* The reboot is the board's to perform, so the core asks for it. */
        pm->fault_state.restart_requested = true;
    } else {
        pm->fault_state.clears_at_usec =
            now_usec + (uint64_t)pm->cfg->fault_clear_hold_usec;
    }
    fault_rec->raised = true;
    fault_rec->active = true;
    uint8_t reported_mask = emit_fault_change(pm, now_usec, out);
    emit_bound_event(pm, 0, PM_EVENT_SUB_FAULT_RAISED,
                     PM_EVENT_LOGS_WARNING, now_usec, out);
    return reported_mask;
}
#endif /* PGM_BENCH */

bool payload_manager_needs_restart(const struct payload_manager *pm)
{
#if PGM_BENCH
    return pm->fault_state.restart_requested;
#else
    (void)pm;
    return false; /* no injected fault, so nothing asks the board for a restart */
#endif
}

/* Run the renewal duty for this tick and return a bitmask of the Function
 * indices whose state report was just emitted, so the scheduled pass can see
 * that a due PAYLOAD_STATE rule is already answered. */
static uint8_t emit_renewals(struct payload_manager *pm, uint64_t now_usec,
                             struct pm_emit *out)
{
    uint8_t renewed_mask = 0;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        struct pm_function_state *st = &pm->functions[i];
        if (!st->renewal_pending || now_usec < st->next_renewal_usec) {
            continue;
        }
        if (now_usec > st->renewal_until_usec) {
            st->renewal_pending = false; /* the tail ran out: quiet */
            continue;
        }
        emit_payload_state(pm, i, now_usec, out);
        st->next_renewal_usec = now_usec + renewal_interval_usec(&pm->cfg->functions[i]);
        renewed_mask |= (uint8_t)(1u << i);
    }
    return renewed_mask;
}

/* The inhibit half of the same duty. § Report Renewal and Display: "It also
 * reports every PAYLOAD_INHIBIT that the catalogue lists during each instance
 * epoch, and renews each one in the same way." With the catalogue absent
 * (ADR-0005) the records this manager names itself — the safe separation
 * timer, link loss and the seeded fault — are the listed inventory, so every
 * record raised this Instance renews at half the shortest validity period its
 * copies carry, from the reserve and whatever else is installed: a record
 * under no rule renews exactly as one under a rule does. A Client that lost
 * the open report then learns the record is held rather than reading silence
 * as clear. Returns the record indices renewed, for the scheduled pass. */
static uint8_t emit_inhibit_renewals(struct payload_manager *pm, uint64_t now_usec,
                                     struct pm_emit *out)
{
    uint8_t renewed_mask = 0;
    uint64_t half_valid_for_usec = inhibit_valid_for_usec(pm) / 2ULL;
    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
        struct pm_inhibit_record *rec = &pm->inhibits[i];
        if (!rec->renewal_pending || now_usec < rec->next_renewal_usec) {
            continue;
        }
        if (now_usec > rec->renewal_until_usec) {
            rec->renewal_pending = false; /* the tail ran out: quiet */
            continue;
        }
        emit_inhibit_reports_filtered(pm, pm_inhibit_descriptors[i].inhibit_id, 0,
                                      now_usec, out);
        rec->next_renewal_usec = now_usec + half_valid_for_usec;
        renewed_mask |= (uint8_t)(1u << i);
    }
    return renewed_mask;
}

/* ---- The served catalogue document (issue #35) ----
 *
 * ADR-0005's follow-on item, in its minimum form: what ICD §4 and §5 fix
 * by hand — identity, the reverse-domain private type keys, the inhibit
 * records and the countdown measurement — becomes a JSON document each
 * build row generates from its own data, served byte-stable to a Client
 * that fetches it. The ICD stays the source of truth for what the
 * document says. */
#define PM_CATALOGUE_NAME "payload_catalogue.json"
#define PM_METADATA_NAME "COMPONENT.metadata"
#define PM_EVENTS_NAME "EVENTS.metadata"
#define PM_CATALOGUE_URI "mftp:///" PM_CATALOGUE_NAME
#define PM_METADATA_URI "mftp:///" PM_METADATA_NAME
#define PM_EVENTS_URI "mftp:///" PM_EVENTS_NAME

/* MAVLink CRC32: reflected polynomial 0xEDB88320, initial value 0, no final
 * XOR — the one the PAYLOAD_CATALOGUE_STATUS field names and MAVLink FTP's
 * CalcFileCRC32 answers with; its check value for "123456789" is 0x2DFD2D88,
 * which the ftp_catalogue suite pins. */
static uint32_t pm_crc32(const uint8_t *bytes, uint16_t len)
{
    uint32_t crc = 0;
    for (uint16_t i = 0; i < len; i++) {
        crc ^= bytes[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc;
}

/* Append one printf-shaped piece to a document buffer, stopping at the end
 * of the buffer rather than running past it. */
static void pm_json_append(char *buf, size_t cap, size_t *off, const char *fmt, ...)
{
    if (*off + 1 >= cap) {
        return; /* the document stops where the buffer ended */
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (n > 0) {
        *off += ((size_t)n < cap - *off - 1) ? (size_t)n : cap - *off - 1;
    }
}

/* The lifecycleEffect of a profile action as the catalogue document names
 * it: the capability-profile schema fixes these strings, and the row's entry
 * carries the generic operation the action mirrors (§ Operations: the action
 * is reported exactly as that operation would be). */
static const char *profile_effect_name(uint8_t effect)
{
    switch (effect) {
    case PAYLOAD_OPERATION_ARM:
        return "arm";
    case PAYLOAD_OPERATION_ACTIVATE:
        return "activate";
    case PAYLOAD_OPERATION_DISARM:
        return "disarm";
    case PAYLOAD_OPERATION_DEACTIVATE:
        return "deactivate";
    default:
        return "none";
    }
}

static void build_catalogue_document(struct payload_manager *pm)
{
    const struct pm_config *cfg = pm->cfg;
    char *buf = (char *)pm->catalogue_bytes;
    size_t cap = sizeof(pm->catalogue_bytes);
    size_t off = 0;
    pm_json_append(buf, cap, &off,
                   "{\"schemaVersion\":1,\"catalogueRevision\":1,"
                   "\"managerEpoch\":%llu,\"payloads\":[{"
                   "\"payloadId\":%u,\"systemId\":%u,\"componentId\":%u,"
                   "\"label\":\"%s\",\"category\":%u,\"functions\":[",
                   (unsigned long long)pm->manager_epoch, cfg->payload_id,
                   cfg->system_id, cfg->component_id, cfg->payload_label,
                   cfg->payload_category);
    for (uint8_t i = 0; i < cfg->function_count; i++) {
        const struct pm_function_config *fn = &cfg->functions[i];
        pm_json_append(buf, cap, &off,
                       "%s{\"functionId\":%u,\"functionType\":%u%s%s%s,"
                       "\"label\":\"%s\"",
                       (i != 0) ? "," : "", fn->function_id, fn->function_type,
                       (fn->private_type_key != NULL) ? ",\"privateTypeKey\":\"" : "",
                       (fn->private_type_key != NULL) ? fn->private_type_key : "",
                       (fn->private_type_key != NULL) ? "\"" : "",
                       fn->function_label);
        /* The bound capability profile (issue #36): what a Client needs to
         * build a PROFILE request — the version to name at step 10, and the
         * ids and payload-operation bindings step 11 resolves against, with
         * the effect and the value schema beside them. The read-only
         * property's value is runtime state, so the document names the
         * property, not its value. */
        if (fn->profile_id != NULL) {
            pm_json_append(buf, cap, &off, ",\"profile\":{\"profileId\":\"%s\","
                           "\"profileVersion\":%u,\"actions\":[",
                           fn->profile_id, fn->profile_version);
            bool first = true;
            for (uint8_t e = 0; e < fn->profile_entry_count; e++) {
                const struct pm_profile_entry *pe = &fn->profile_entries[e];
                if (pe->item != PM_PROFILE_ITEM_ACTION) {
                    continue;
                }
                pm_json_append(buf, cap, &off,
                               "%s{\"actionId\":%u,\"bindingId\":%u,"
                               "\"lifecycleEffect\":\"%s\"}",
                               first ? "" : ",", pe->id, pe->binding_id,
                               profile_effect_name(pe->lifecycle_effect));
                first = false;
            }
            pm_json_append(buf, cap, &off, "],\"properties\":[");
            first = true;
            for (uint8_t e = 0; e < fn->profile_entry_count; e++) {
                const struct pm_profile_entry *pe = &fn->profile_entries[e];
                if (pe->item != PM_PROFILE_ITEM_INT_READ_WRITE &&
                    pe->item != PM_PROFILE_ITEM_STR_READ) {
                    continue; /* actions and events are listed on their own */
                }
                if (pe->item == PM_PROFILE_ITEM_STR_READ) {
                    pm_json_append(buf, cap, &off,
                                   "%s{\"propertyId\":%u,\"readBindingId\":%u,"
                                   "\"valueType\":\"string\"}",
                                   first ? "" : ",", pe->id, pe->binding_id);
                } else {
                    pm_json_append(buf, cap, &off,
                                   "%s{\"propertyId\":%u,\"readBindingId\":%u,"
                                   "\"writeBindingId\":%u,\"valueType\":\"integer\","
                                   "\"minimum\":%d,\"maximum\":%d}",
                                   first ? "" : ",", pe->id, pe->binding_id,
                                   pe->write_binding_id, (int)pe->minimum,
                                   (int)pe->maximum);
                }
                first = false;
            }
            /* The bound events and the eventScope that composes their wire
             * ids (issue #33): § Event Bindings puts the namespace on the
             * catalogue's profile reference and the eventIds in the
             * profile — here the scope is this component's own id, the
             * documented default, and a Client's composed
             * (scope << 24 | eventId) is what the EVENT frames carry. */
            pm_json_append(buf, cap, &off, "],\"eventScope\":%u,\"events\":[",
                           cfg->component_id);
            first = true;
            for (uint8_t e = 0; e < fn->profile_entry_count; e++) {
                const struct pm_profile_entry *pe = &fn->profile_entries[e];
                if (pe->item != PM_PROFILE_ITEM_EVENT) {
                    continue;
                }
                pm_json_append(buf, cap, &off,
                               "%s{\"eventId\":%u,\"bindingId\":%u}",
                               first ? "" : ",", pe->id, pe->binding_id);
                first = false;
            }
            pm_json_append(buf, cap, &off, "]}");
        }
        pm_json_append(buf, cap, &off, "}");
    }
    pm_json_append(buf, cap, &off, "],\"inhibitRecords\":[");
    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
        pm_json_append(buf, cap, &off, "%s{\"inhibitId\":%u,\"reason\":%u}",
                       (i != 0) ? "," : "", pm_inhibit_descriptors[i].inhibit_id,
                       pm_inhibit_descriptors[i].reason);
    }
    pm_json_append(buf, cap, &off,
                   "],\"measurements\":[{\"measurementId\":%u,\"kind\":%u,"
                   "\"role\":%u}]}]}",
                   PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                   PAYLOAD_MEASUREMENT_KIND_DURATION_REMAINING_S,
                   PAYLOAD_INHIBIT_MEASUREMENT_ROLE_REMAINING_UNTIL_CLEAR);
    pm->catalogue_len = (uint16_t)off;
    pm->catalogue_crc32 = pm_crc32(pm->catalogue_bytes, pm->catalogue_len);
}

/* The general metadata file COMPONENT_METADATA names: it lists the served
 * catalogue with its URI, the entry the discovery path reads, and the
 * events metadata file defining the bound events — § Event Bindings sends
 * a Client to COMP_METADATA_TYPE_EVENTS for exactly that. No CRC on the
 * entries, as the payload metadata service directs for a catalogue. */
static void build_general_metadata(struct payload_manager *pm)
{
    char *buf = (char *)pm->metadata_bytes;
    size_t cap = sizeof(pm->metadata_bytes);
    size_t off = 0;
    pm_json_append(buf, cap, &off,
                   "{\"version\":1,\"metadataTypes\":[{\"type\":%u,"
                   "\"uri\":\"%s\"},{\"type\":%u,\"uri\":\"%s\"}]}",
                   (unsigned)COMP_METADATA_TYPE_PAYLOAD_CATALOGUE,
                   PM_CATALOGUE_URI,
                   (unsigned)COMP_METADATA_TYPE_EVENTS, PM_EVENTS_URI);
    pm->metadata_len = (uint16_t)off;
    pm->metadata_crc32 = pm_crc32(pm->metadata_bytes, pm->metadata_len);
}

/* The events metadata file the general file lists: each event the bound
 * profile declares, defined under its composed wire id — § Event Bindings
 * requires the sending component's events metadata to define the event
 * under the ID the eventScope gives — with the identity arguments first
 * (payload_id, function_id, instance_epoch) and no data argument: the
 * events bound here notify and carry nothing the reports do not already
 * state. */
static const char *event_def_name(uint16_t event_id)
{
    switch (event_id) {
    case PM_EVENT_SUB_ACTIVATION_COMPLETED:
        return "activation_completed";
    case PM_EVENT_SUB_FAULT_RAISED:
        return "fault_raised";
    case PM_EVENT_SUB_FAULT_CLEARED:
        return "fault_cleared";
    default:
        return NULL; /* an unlisted eventId defines no name */
    }
}

static void build_events_document(struct payload_manager *pm)
{
    char *buf = (char *)pm->events_bytes;
    size_t cap = sizeof(pm->events_bytes);
    size_t off = 0;
    pm_json_append(buf, cap, &off, "{\"version\":1,\"events\":[");
    bool first = true;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        const struct pm_function_config *fn = &pm->cfg->functions[i];
        for (uint8_t e = 0; e < fn->profile_entry_count; e++) {
            const struct pm_profile_entry *pe = &fn->profile_entries[e];
            if (pe->item != PM_PROFILE_ITEM_EVENT) {
                continue;
            }
            const char *name = event_def_name(pe->id);
            if (name == NULL) {
                continue;
            }
            pm_json_append(buf, cap, &off,
                           "%s{\"id\":%u,\"name\":\"%s\",\"arguments\":["
                           "\"payload_id:uint16\",\"function_id:uint16\","
                           "\"instance_epoch:uint64\"]}",
                           first ? "" : ",",
                           (unsigned)(((uint32_t)pm->cfg->component_id << 24) |
                                      pe->id),
                           name);
            first = false;
        }
    }
    pm_json_append(buf, cap, &off, "]}");
    pm->events_len = (uint16_t)off;
    pm->events_crc32 = pm_crc32(pm->events_bytes, pm->events_len);
}

static void emit_catalogue_status(struct payload_manager *pm,
                                  uint64_t now_usec, uint8_t requester_sysid,
                                  uint8_t requester_compid, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    mavlink_payload_catalogue_status_t cs;
    memset(&cs, 0, sizeof(cs));
    cs.manager_epoch = pm->manager_epoch;
    cs.observation_time_usec = now_usec;
    cs.report_sequence = ++pm->catalogue_report_sequence;
    /* The correlation key of the request this status answers, consumed so
     * the next copy — streamed or broadcast — carries 0 again. */
    cs.request_id = pm->catalogue_request_id;
    cs.session_id = pm->catalogue_session_id;
    pm->catalogue_request_id = 0;
    pm->catalogue_session_id = 0;
    cs.payload_count = 1;
    cs.function_count = pm->cfg->function_count;
    cs.original_system_id = pm->cfg->system_id;
    cs.original_component_id = pm->cfg->component_id;
    cs.requester_system_id = requester_sysid;
    cs.requester_component_id = requester_compid;
    /* The catalogue is served: the build row's document is downloadable
     * over the read-only File Transfer server, byte-stable for the manager
     * epoch, so the revision is the constant 1 the document itself names. */
    cs.catalogue_state = PAYLOAD_CATALOGUE_STATE_AVAILABLE;
    cs.catalogue_revision = 1;
    cs.catalogue_file_crc = pm->catalogue_crc32;
    cs.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    /* definition_manifest_sha256 stays all-zero: the manifest is unfilled. */
    cs.target_system = requester_sysid;
    cs.target_component = requester_compid;
    mavlink_msg_payload_catalogue_status_encode(pm->cfg->system_id,
                                                pm->cfg->component_id,
                                                &out->msgs[out->count++], &cs);
}

/* ---- Bound events and the Events interface (issue #33) ----
 *
 * The profile mechanism binds events as row data, and § Events lets only
 * bound events reach a Client, over the output path's reserve for
 * change-driven traffic: the occurrences a profile names put an EVENT on
 * the wire when they happen — nothing about them is scheduled, so nothing
 * about them is capacity-suspended. The sequence, the retransmit buffer,
 * the periodic CURRENT_EVENT_SEQUENCE and the REQUEST_EVENT answer are the
 * Events interface's own machinery (Sending Events,
 * https://mavlink.io/en/services/events.html). */

/* Whether the Function's bound profile lists this eventId: the binding is
 * what lets an event reach a Client at all, so an unbound Function's
 * occurrences stay silent. */
static bool profile_declares_event(const struct pm_function_config *fn,
                                   uint16_t event_id)
{
    for (uint8_t i = 0; i < fn->profile_entry_count; i++) {
        if (fn->profile_entries[i].item == PM_PROFILE_ITEM_EVENT &&
            fn->profile_entries[i].id == event_id) {
            return true;
        }
    }
    return false;
}

/* Whether this row binds events anywhere: the checklist sends
 * CURRENT_EVENT_SEQUENCE "when the Payload Manager sends a function's
 * events", and a row that binds none sends none. */
static bool pm_row_sends_events(const struct payload_manager *pm)
{
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        const struct pm_function_config *fn = &pm->cfg->functions[i];
        for (uint8_t e = 0; e < fn->profile_entry_count; e++) {
            if (fn->profile_entries[e].item == PM_PROFILE_ITEM_EVENT) {
                return true;
            }
        }
    }
    return false;
}

/* Put one bound event on the wire from the change-driven reserve. The wire
 * id composes the eventScope — the sending component's own component id,
 * § Event Bindings' default — with the profile eventId. The arguments are
 * the identity arguments first and only: payload_id, function_id and
 * instance_epoch, little-endian, exactly as § Event Bindings lays them out
 * (§ Events: an event only notifies, and the state, inhibit and measurement
 * reports stay the state of record, so the events bound here carry no data
 * arguments of their own). */
static void emit_bound_event(struct payload_manager *pm, uint8_t fn_index,
                             uint16_t event_id, uint8_t log_levels,
                             uint64_t now_usec, struct pm_emit *out)
{
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    if (!profile_declares_event(fn, event_id)) {
        return;
    }
    mavlink_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.destination_system = 0; /* broadcast: every receiver sees every event */
    ev.destination_component = MAV_COMP_ID_ALL;
    ev.id = ((uint32_t)pm->cfg->component_id << 24) | event_id;
    ev.event_time_boot_ms = (uint32_t)(now_usec / 1000ULL);
    ev.sequence = (uint16_t)(pm->event_sequence + 1u); /* wraps, as required */
    ev.log_levels = log_levels;
    uint8_t *a = ev.arguments;
    a[0] = (uint8_t)(pm->cfg->payload_id & 0xff);
    a[1] = (uint8_t)(pm->cfg->payload_id >> 8);
    a[2] = (uint8_t)(fn->function_id & 0xff);
    a[3] = (uint8_t)(fn->function_id >> 8);
    for (uint8_t i = 0; i < 8; i++) {
        a[4 + i] = (uint8_t)((pm->instance_epoch >> (8u * i)) & 0xff);
    }
    pm->event_sequence = ev.sequence;
    mavlink_message_t msg;
    mavlink_msg_event_encode(pm->cfg->system_id, pm->cfg->component_id, &msg,
                             &ev);
    /* The retransmit buffer takes every event the sequence numbered, even
     * one the emit set had no room for: a Client that missed it asks for it
     * back and finds it there (Sending Events). */
    pm->event_ring[pm->event_next] = msg;
    pm->event_next = (uint8_t)((pm->event_next + 1u) % PM_EVENT_RING);
    if (pm->event_count < PM_EVENT_RING) {
        pm->event_count++;
    }
    if (out->count < PM_MAX_EMIT) {
        out->msgs[out->count++] = msg;
    }
}

/* The Events interface's regular broadcast: "Broadcast
 * CURRENT_EVENT_SEQUENCE with the latest sequence number at a regular
 * interval (nominally every 3 seconds). This allows receivers to detect
 * lost events even if no new events are sent." Protocol traffic on the
 * reserve beside the heartbeat; the reset flag rides the first broadcast
 * after a sequence reset and no later one. */
static void emit_current_event_sequence(struct payload_manager *pm,
                                        uint64_t now_usec, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return; /* the next tick owes it yet */
    }
    mavlink_msg_current_event_sequence_pack(
        pm->cfg->system_id, pm->cfg->component_id, &out->msgs[out->count++],
        pm->event_sequence,
        pm->event_reset_flag ? MAV_EVENT_CURRENT_SEQUENCE_FLAGS_RESET : 0);
    pm->event_reset_flag = false;
    pm->last_event_seq_usec = now_usec;
}

static void emit_command_ack(const struct payload_manager *pm, uint16_t command,
                             uint8_t result, uint8_t requester_sysid,
                             uint8_t requester_compid, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    mavlink_msg_command_ack_pack(pm->cfg->system_id, pm->cfg->component_id,
                                 &out->msgs[out->count++],
                                 command, result,
                                 255, /* progress: unknown */
                                 0,   /* result_param2 */
                                 requester_sysid, requester_compid);
}

/* ---- Stream rules: MAV_CMD_SET_MESSAGE_INTERVAL ----
 *
 * The dialect puts the selectors of this command one place over from the
 * one-shot request, because parameter 2 carries the interval there:
 * parameter 1 message id, 2 interval in microseconds, 3 payload_id,
 * 4 function_id, 5 the record selector (resource_id, inhibit_id or
 * measurement_id), 6 unused. Zero is a wildcard at every selector level,
 * -1 removes the identical rule and 0 restores this payload type's default
 * for that report. */

/* Command parameters arrive as floats and the dialect lets a client leave an
 * unused one at NaN, which the receiver reads as 0. Settling NaN first keeps
 * every float-to-integer conversion defined. */
static bool param_is_nan(float p)
{
    return p != p;
}

static uint32_t message_id_param(float p)
{
    return param_is_nan(p) ? 0u : (uint32_t)p;
}

static uint16_t selector_param(float p)
{
    return param_is_nan(p) ? 0u : (uint16_t)p;
}

static int32_t interval_param(float p)
{
    return param_is_nan(p) ? 0 : (int32_t)p;
}

/* Selector parameters are exact whole numbers from 0 to 65534; 65535 is
 * reserved (Querying and Streaming Reports). NaN reads as 0, the wildcard —
 * the dialect's tolerance for an unused parameter, settled at this seam by
 * commit bc60e42 — so it stays valid and never DENIED here. */
static bool selector_param_is_valid(float p)
{
    if (param_is_nan(p)) {
        return true;
    }
    if (!(p >= 0.0f) || p > 65534.0f) {
        return false; /* negative, out of range, reserved, or non-finite */
    }
    return p == (float)(int32_t)p; /* fractional */
}

/* The interval of MAV_CMD_SET_MESSAGE_INTERVAL: -1 removes, 0 restores the
 * payload type's default, a positive whole number schedules. NaN has no
 * reading here — the wildcard belongs to the selectors — so a non-finite
 * interval is DENIED, as is a fractional one or a number below -1
 * (Command Results). */
static bool interval_param_is_valid(float p)
{
    if (param_is_nan(p)) {
        return false;
    }
    if (!(p >= -1.0f) || p >= 2147483648.0f) {
        return false; /* below -1, out of int32 range, or non-finite */
    }
    return p == (float)(int32_t)p; /* fractional */
}

/* An unused parameter is permitted at zero, or at NaN where the command
 * allows it; anything else is DENIED and changes nothing
 * (Command Results). */
static bool unused_param_is_clear(float p)
{
    return param_is_nan(p) || p == 0.0f;
}

/* A parameter the selector table fixes at zero for both commands: the Response
 * target (parameter 7) and MAV_CMD_REQUEST_MESSAGE's spare parameters 5 and 6,
 * which — unlike MAV_CMD_SET_MESSAGE_INTERVAL's single spare — carry no NaN
 * tolerance (Querying and Streaming Reports, selector parameter table). NaN is
 * not zero, so it fails here. */
static bool param_is_zero(float p)
{
    return !param_is_nan(p) && p == 0.0f;
}

/* The correlation key of a PAYLOAD_CATALOGUE_STATUS request: command
 * parameters 4 and 5 carry its request_id and session_id, whole numbers in
 * 0-16777215 (PAYLOAD_CATALOGUE_STATUS in military.xml). 0, and NaN read as
 * 0, asks for no key; the reply then answers 0 as an unsolicited status
 * reads. */
static bool catalogue_key_param(float p, uint32_t *key)
{
    if (param_is_nan(p)) {
        *key = 0;
        return true;
    }
    if (!(p >= 0.0f) || p > 16777215.0f || p != (float)(int32_t)p) {
        return false; /* negative, out of range, fractional or non-finite */
    }
    *key = (uint32_t)p;
    return true;
}

/* ---- The report routes: one table keyed by message id ----
 *
 * The message id a Client names picks the report three ways at once: which
 * stream kind its default interval is filed under, what a due Stream rule
 * emits, and what a REQUEST_MESSAGE pull can produce. One row per
 * streamable report owns all three, so adding a report is one row plus its
 * emit function — not a cascade to repeat in three places. */

/* One fresh observation of the report the selector tuple names, filed under
 * every Function it selects. renewed_mask answers the renewal duty's share
 * of a scheduled pass (a pull passes 0); requester_sysid and
 * requester_compid are who a PAYLOAD_CATALOGUE_STATUS names — 0,0 for an
 * unscheduled broadcast, the Client for a pull. */
struct pm_report_route {
    uint32_t message_id;
    enum pm_stream_kind kind;
    void (*emit)(struct payload_manager *pm, const struct pm_selector_tuple *sel,
                 uint64_t now_usec, uint8_t renewed_mask,
                 uint8_t requester_sysid, uint8_t requester_compid,
                 struct pm_emit *out);
};

static void emit_route_info(struct payload_manager *pm,
                            const struct pm_selector_tuple *sel,
                            uint64_t now_usec, uint8_t renewed_mask,
                            uint8_t requester_sysid, uint8_t requester_compid,
                            struct pm_emit *out)
{
    (void)renewed_mask;
    (void)requester_sysid;
    (void)requester_compid;
    if (!selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (!selector_matches(sel->function_selector,
                              pm->cfg->functions[i].function_id)) {
            continue;
        }
        if (!pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                        0)) {
            continue;
        }
        emit_payload_info(pm, i, now_usec, out);
    }
}

static void emit_route_state(struct payload_manager *pm,
                             const struct pm_selector_tuple *sel,
                             uint64_t now_usec, uint8_t renewed_mask,
                             uint8_t requester_sysid, uint8_t requester_compid,
                             struct pm_emit *out)
{
    (void)requester_sysid;
    (void)requester_compid;
    if (!selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (!selector_matches(sel->function_selector,
                              pm->cfg->functions[i].function_id)) {
            continue;
        }
        if ((renewed_mask >> i) & 1u) {
            continue; /* the renewal already sent this report this tick */
        }
        if (!pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                        0)) {
            continue;
        }
        emit_payload_state(pm, i, now_usec, out);
    }
}

static void emit_route_resource(struct payload_manager *pm,
                                const struct pm_selector_tuple *sel,
                                uint64_t now_usec, uint8_t renewed_mask,
                                uint8_t requester_sysid, uint8_t requester_compid,
                                struct pm_emit *out)
{
    (void)renewed_mask;
    (void)requester_sysid;
    (void)requester_compid;
    if (!selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        /* The pool report is filed under each advertising Function; the
         * record selector is the resource id it names. */
        if (!selector_matches(sel->function_selector,
                              pm->cfg->functions[i].function_id) ||
            !selector_matches(sel->record_selector, pm->cfg->resource_id) ||
            !function_advertises_resource(&pm->cfg->functions[i])) {
            continue;
        }
        if (!pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                        pm->cfg->resource_id)) {
            continue;
        }
        emit_payload_resource(pm, i, now_usec, out);
    }
}

static void emit_route_inhibit(struct payload_manager *pm,
                               const struct pm_selector_tuple *sel,
                               uint64_t now_usec, uint8_t renewed_mask,
                               uint8_t requester_sysid, uint8_t requester_compid,
                               struct pm_emit *out)
{
    (void)renewed_mask;
    (void)requester_sysid;
    (void)requester_compid;
    if (!selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    /* One fresh observation of each raised record whose selectors match;
     * a record never raised has no schedule to keep. */
    emit_raised_inhibit_reports(pm, sel->function_selector,
                                sel->record_selector, now_usec, out);
}

static void emit_route_measurement(struct payload_manager *pm,
                                   const struct pm_selector_tuple *sel,
                                   uint64_t now_usec, uint8_t renewed_mask,
                                   uint8_t requester_sysid, uint8_t requester_compid,
                                   struct pm_emit *out)
{
    (void)renewed_mask;
    (void)requester_sysid;
    (void)requester_compid;
    if (!selector_matches(sel->payload_selector, pm->cfg->payload_id) ||
        !selector_matches(sel->record_selector,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING)) {
        return;
    }
    emit_measurement_reports(pm, sel->function_selector, now_usec, out);
}

static void emit_route_catalogue_status(struct payload_manager *pm,
                                        const struct pm_selector_tuple *sel,
                                        uint64_t now_usec, uint8_t renewed_mask,
                                        uint8_t requester_sysid,
                                        uint8_t requester_compid,
                                        struct pm_emit *out)
{
    (void)renewed_mask;
    if (!selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    /* The catalogue status is one payload-level record: 0,0 has no Function or
     * record dimension, so every rule naming this message selects it and the
     * shortest of their intervals schedules it. */
    if (!pass_rule_schedules_record(pm, 0, 0)) {
        return;
    }
    emit_catalogue_status(pm, now_usec, requester_sysid, requester_compid, out);
}

static const struct pm_report_route pm_report_routes[] = {
    {MAVLINK_MSG_ID_PAYLOAD_INFO,             PM_STREAM_INFO,             emit_route_info},
    {MAVLINK_MSG_ID_PAYLOAD_STATE,            PM_STREAM_STATE,            emit_route_state},
    {MAVLINK_MSG_ID_PAYLOAD_RESOURCE,         PM_STREAM_RESOURCE,         emit_route_resource},
    {MAVLINK_MSG_ID_PAYLOAD_INHIBIT,          PM_STREAM_INHIBIT,          emit_route_inhibit},
    {MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,      PM_STREAM_MEASUREMENT,      emit_route_measurement},
    {MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, PM_STREAM_CATALOGUE_STATUS, emit_route_catalogue_status},
};

#define PM_REPORT_ROUTE_COUNT \
    (sizeof(pm_report_routes) / sizeof(pm_report_routes[0]))

/* The route a message id names, or NULL when it names no report this
 * manager can put on a schedule or produce for a pull. */
static const struct pm_report_route *pm_report_route_for(uint32_t message_id)
{
    for (uint8_t i = 0; i < PM_REPORT_ROUTE_COUNT; i++) {
        if (pm_report_routes[i].message_id == message_id) {
            return &pm_report_routes[i];
        }
    }
    return NULL;
}

/* Which streamable report a message id names, or -1 when the id is not a
 * report this manager can put on a schedule. */
static int pm_stream_kind_of(uint32_t message_id)
{
    const struct pm_report_route *route = pm_report_route_for(message_id);
    return route != NULL ? (int)route->kind : -1;
}

void payload_manager_announce_startup(struct payload_manager *pm,
                                      uint64_t now_usec, struct pm_emit *out)
{
    out->count = 0;
    struct pm_selector_tuple sel = {
        .message_id = MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
        .payload_selector = pm->cfg->payload_id,
    };
    /* An unscheduled report is broadcast, so the requester pair is 0,0. */
    emit_route_catalogue_status(pm, &sel, now_usec, 0, 0, 0, out);
    sel.message_id = MAVLINK_MSG_ID_PAYLOAD_INFO;
    emit_route_info(pm, &sel, now_usec, 0, 0, 0, out);
}

/* Whether the selector tuple names only things that exist right now: the
 * payload this manager presents, a Function of the payload table, and for
 * the record-level reports a record with that id — the one pool for a
 * resource, and for an inhibit or a measurement the record the manager
 * defines for the whole epoch, whatever it reports at this instant:
 * whether a defined record is raised or counting right now is a currency
 * question, and an existing record with no current report is the empty
 * ACCEPTED answer, not a missing record. A wildcard (0)
 * selects whatever currently exists and so names nothing that could be
 * missing. (Command Results: a query, or a rate other than -1, naming a
 * payload, function, or record that does not exist is FAILED.)
 * The catalogue status is one payload-level record: its Function and
 * record levels have nothing for the selector to narrow. */
static bool selectors_name_existing(const struct payload_manager *pm,
                                    uint32_t message_id,
                                    const struct pm_selector_tuple *sel,
                                     uint64_t now_usec)
{
    (void)now_usec; /* existence is an epoch question, not a currency one */
    if (!selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return false;
    }
    if (message_id == MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) {
        return true;
    }
    if (sel->function_selector != 0) {
        bool found = false;
        for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
            if (pm->cfg->functions[i].function_id == sel->function_selector) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    switch (message_id) {
    case MAVLINK_MSG_ID_PAYLOAD_RESOURCE:
        return selector_matches(sel->record_selector, pm->cfg->resource_id);
    case MAVLINK_MSG_ID_PAYLOAD_INHIBIT:
        if (sel->record_selector == 0) {
            return true;
        }
        /* Each defined inhibit record exists for the whole epoch, like the
         * countdown above: whether it is raised right now is a currency
         * question, so naming a defined record that holds nothing is the
         * empty ACCEPTED answer, not FAILED. FAILED is reserved for an
         * inhibit id this manager has never defined. */
        for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
            if (pm_inhibit_descriptors[i].inhibit_id == sel->record_selector) {
                return true;
            }
        }
        return false;
    case MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT:
        if (sel->record_selector == 0) {
            return true;
        }
        /* The countdown record exists for the whole epoch: it is the one
         * measurement this manager defines. Whether it is reporting right now
         * (its window holds) is a currency question — § Incomplete Exchanges
         * calls an existing record with no current report "not current", not
         * "absent" — so a query naming it outside its window is the empty
         * ACCEPTED answer, not FAILED. FAILED is reserved for a measurement id
         * this manager has never defined. */
        return sel->record_selector == PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING;
    default:
        return true; /* INFO and STATE carry no record level */
    }
}

static struct pm_stream_rule *find_stream_rule(struct payload_manager *pm,
                                               const struct pm_selector_tuple *sel)
{
    for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
        struct pm_stream_rule *rule = &pm->rules[i];
        if (!rule->in_use) {
            continue;
        }
        if (rule->sel.message_id == sel->message_id &&
            rule->sel.payload_selector == sel->payload_selector &&
            rule->sel.function_selector == sel->function_selector &&
            rule->sel.record_selector == sel->record_selector) {
            return rule;
        }
    }
    return NULL;
}

/* Claim a free rule slot, or NULL when the fixed table is full: nothing is
 * evicted any more — over capacity the install answers
 * MAV_RESULT_TEMPORARILY_REJECTED and leaves every existing rule exactly as
 * it was, so a Client never loses a rule it installed earlier (Querying and
 * Streaming Reports). */
static struct pm_stream_rule *claim_stream_rule(struct payload_manager *pm)
{
    for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
        if (!pm->rules[i].in_use) {
            return &pm->rules[i];
        }
    }
    return NULL;
}

/* ---- Output-path capacity: the worst-case load of the schedule ----
 *
 * "Each output path has a configured budget for periodic reports, a reserve
 * for command, protocol, change-driven, and safety-relevant traffic, and a
 * maximum inventory of every record type a wildcard can select. ... Before
 * accepting a positive interval, the Payload Manager computes the
 * worst-case load of the whole schedule, counting complete frames (header,
 * payload, checksum, signature, and transport framing) and assuming the
 * maximum inventory for wildcards. If the load exceeds the budget, it
 * answers MAV_RESULT_TEMPORARILY_REJECTED and leaves existing rules
 * unchanged." (Querying and Streaming Reports)
 *
 * One scheduled record at one interval is one complete frame per period,
 * so the load is frames per second, carried as milli-frames per second to
 * stay in integers. The computation charges each record once at the
 * interval it resolves to — the shortest among the rules that match it,
 * exactly as emission resolves it (record_scheduling_rule) — so a rule
 * fully shadowed by a shorter one over the same records adds nothing,
 * while a rule that adds a record or shortens a record's resolved interval
 * does. Wildcards are charged at the configured maximum inventory: the
 * worst case a wildcard may select, not the count that happens to exist
 * right now, so each dimension a wildcard rule is broad on is padded with
 * ghost records no concrete selector names. A suspended rule emits nothing
 * and is charged nothing. */

/* Ghost ids stand for the inventory a wildcard may yet select; every real
 * id this manager uses is far below this base. */
#define PM_CAP_GHOST_ID_BASE 60000u
/* Bound on the per-type enumeration: an inventory configured beyond this
 * is charged as if it were this. */
#define PM_CAP_MAX_RECORD_IDS 20u

/* Whether one message type has a record level a selector can narrow: the
 * three record-keyed reports do; INFO, STATE and the catalogue status do
 * not. Shared by the load enumeration and the breadth measure below, so
 * the two can never disagree about which levels a rule is actually broad
 * on. */
static bool message_has_record_level(uint32_t message_id)
{
    return message_id == MAVLINK_MSG_ID_PAYLOAD_RESOURCE ||
           message_id == MAVLINK_MSG_ID_PAYLOAD_INHIBIT ||
           message_id == MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT;
}

/* Milli-frames per second one record schedules at; 0 for no schedule. */
static uint64_t pm_mfps_for_interval(uint32_t interval_usec)
{
    return interval_usec == 0 ? 0 : 1000000000ULL / interval_usec;
}

/* The periodic budget in milli-frames per second; 0 in the row reads as no
 * cap, so a table that models no output-path capacity never refuses. */
static uint64_t pm_link_budget_mfps(const struct payload_manager *pm)
{
    if (pm->cfg->bench_link_periodic_budget_fps == 0) {
        return UINT64_MAX / 4;
    }
    return (uint64_t)pm->cfg->bench_link_periodic_budget_fps * 1000ULL;
}

/* The inventory a wildcard is charged at per record type; 0 in the row
 * charges wildcards at what exists today (no ghost padding). */
static uint16_t pm_link_max_inventory(const struct payload_manager *pm)
{
    uint16_t inventory = pm->cfg->bench_link_max_wildcard_inventory;
    if (inventory > PM_CAP_MAX_RECORD_IDS) {
        inventory = PM_CAP_MAX_RECORD_IDS;
    }
    return inventory;
}

/* Whether a rule counts toward the schedule: installed, not suspended, and
 * scheduled at a non-zero effective interval. */
static bool rule_schedules(const struct payload_manager *pm,
                           const struct pm_stream_rule *rule)
{
    return rule->in_use && !rule->suspended &&
           rule_interval_usec(pm, rule) != 0;
}

/* The worst-case periodic load of the whole schedule in milli-frames per
 * second. extra_sel/extra_interval_usec, when extra_sel is non-NULL, is a
 * candidate rule standing in for the tuple it names: the rule with the same
 * tuple is replaced, so its old interval is not charged, and a fresh tuple
 * joins the schedule. The candidate is what the install-time check runs
 * with; the suspension pass runs it with no candidate to read the schedule
 * as installed. */
static uint64_t pm_schedule_load_mfps(const struct payload_manager *pm,
                                      const struct pm_selector_tuple *extra_sel,
                                      uint32_t extra_interval_usec)
{
    uint64_t load_mfps = 0;
    uint16_t inventory = pm_link_max_inventory(pm);

    for (uint8_t r = 0; r < PM_REPORT_ROUTE_COUNT; r++) {
        uint32_t message_id = pm_report_routes[r].message_id;
        bool catalogue = message_id == MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS;

        /* Pass one: which rules are in the running for this type, and which
         * dimensions they leave wild. */
        bool any = extra_sel != NULL && extra_sel->message_id == message_id &&
                   extra_interval_usec != 0;
        bool fn_wild = any && extra_sel->function_selector == 0;
        bool rec_wild = any && extra_sel->record_selector == 0;
        for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
            const struct pm_stream_rule *rule = &pm->rules[i];
            if (!rule_schedules(pm, rule) ||
                rule->sel.message_id != message_id) {
                continue;
            }
            if (extra_sel != NULL && tuple_same_rule(&rule->sel, extra_sel)) {
                continue; /* the candidate replaces this rule's charge */
            }
            any = true;
            if (rule->sel.function_selector == 0) {
                fn_wild = true;
            }
            if (rule->sel.record_selector == 0) {
                rec_wild = true;
            }
        }
        if (!any) {
            continue;
        }

        /* The record space of one type: the catalogue status is the single
         * payload-level record; the Function-keyed reports are one record
         * per Function; the record-keyed reports are one record per record
         * id of the type, filed under each Function that advertises the
         * capability, so their Function dimension rides too. Each dimension
         * a wildcard is broad on is padded to the maximum inventory. */
        uint16_t fn_ids[PM_CAP_MAX_RECORD_IDS];
        uint16_t rec_ids[PM_CAP_MAX_RECORD_IDS];
        uint8_t fn_count = 0;
        uint8_t rec_count = 0;

        if (catalogue) {
            fn_ids[fn_count++] = 0;
            rec_ids[rec_count++] = 0;
        } else {
            bool rec_level = message_has_record_level(message_id);
            for (uint8_t i = 0; i < pm->cfg->function_count &&
                                fn_count < PM_CAP_MAX_RECORD_IDS; i++) {
                fn_ids[fn_count++] = pm->cfg->functions[i].function_id;
            }
            if (fn_wild) {
                while (fn_count < inventory && fn_count < PM_CAP_MAX_RECORD_IDS) {
                    uint16_t ghost = (uint16_t)(PM_CAP_GHOST_ID_BASE + fn_count);
                    fn_ids[fn_count] = ghost;
                    fn_count++;
                }
            }
            if (rec_level) {
                switch (message_id) {
                case MAVLINK_MSG_ID_PAYLOAD_RESOURCE:
                    rec_ids[rec_count++] = pm->cfg->resource_id;
                    break;
                case MAVLINK_MSG_ID_PAYLOAD_INHIBIT:
                    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
                        rec_ids[rec_count++] =
                            pm_inhibit_descriptors[i].inhibit_id;
                    }
                    break;
                default:
                    rec_ids[rec_count++] =
                        PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING;
                    break;
                }
                if (rec_wild) {
                    while (rec_count < inventory &&
                           rec_count < PM_CAP_MAX_RECORD_IDS) {
                        uint16_t ghost =
                            (uint16_t)(PM_CAP_GHOST_ID_BASE + rec_count);
                        rec_ids[rec_count] = ghost;
                        rec_count++;
                    }
                }
            } else {
                /* INFO and STATE carry no record level: one dimension with
                 * nothing for a record selector to narrow. */
                rec_ids[rec_count++] = 0;
            }
        }

        /* Pass two: charge each record once at its resolved interval — the
         * shortest among the rules that select it, candidate included, the
         * same resolution the emission pass makes. */
        for (uint8_t f = 0; f < fn_count; f++) {
            for (uint8_t c = 0; c < rec_count; c++) {
                uint32_t resolved = 0;
                for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
                    const struct pm_stream_rule *rule = &pm->rules[i];
                    if (!rule_schedules(pm, rule)) {
                        continue;
                    }
                    if (extra_sel != NULL &&
                        tuple_same_rule(&rule->sel, extra_sel)) {
                        continue;
                    }
                    if (!tuple_selects_record(&rule->sel, message_id,
                                              pm->cfg->payload_id,
                                              fn_ids[f], rec_ids[c])) {
                        continue;
                    }
                    uint32_t interval = rule_interval_usec(pm, rule);
                    if (resolved == 0 || interval < resolved) {
                        resolved = interval;
                    }
                }
                if (extra_sel != NULL &&
                    extra_sel->message_id == message_id &&
                    extra_interval_usec != 0 &&
                    tuple_selects_record(extra_sel, message_id,
                                         pm->cfg->payload_id,
                                         fn_ids[f], rec_ids[c]) &&
                    (resolved == 0 || extra_interval_usec < resolved)) {
                    resolved = extra_interval_usec;
                }
                load_mfps += pm_mfps_for_interval(resolved);
            }
        }
    }
    return load_mfps;
}

/* How broad a rule is: the count of selector levels that still select
 * everything at a level the message actually has. Suspension goes "broader
 * wildcards before narrower rules"; this is the measure of broad, and a
 * wildcard on a level the report does not carry (a record selector on
 * PAYLOAD_STATE) is not breadth. */
static uint8_t pm_capacity_rule_breadth(uint32_t message_id,
                                        const struct pm_selector_tuple *sel)
{
    uint8_t breadth = sel->payload_selector == 0 ? 1 : 0;
    if (message_id != MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS &&
        sel->function_selector == 0) {
        breadth++;
    }
    if (message_has_record_level(message_id) && sel->record_selector == 0) {
        breadth++;
    }
    return breadth;
}

/* Minimum spacing between capacity STATUSTEXTs, so a rule flapping across
 * the budget boundary "cannot flood the link that is already short of
 * capacity" (Querying and Streaming Reports). A module rate, not protocol
 * data; the frames it spaces out are the ones the spec demands. */
#define PM_CAPACITY_STATUSTEXT_MIN_USEC 1000000ULL

/* The capacity STATUSTEXT — the first kind this manager emits. The report
 * section's close demands it "when a rule is suspended or resumed",
 * rate-limited; the severity tells the two apart on the wire. */
static void emit_capacity_status_text(struct payload_manager *pm, bool resumed,
                                      uint64_t now_usec, struct pm_emit *out)
{
    if (pm->capacity_text_sent &&
        now_usec - pm->last_capacity_text_usec <
            PM_CAPACITY_STATUSTEXT_MIN_USEC) {
        return; /* rate-limited: the event happened, the link is not charged */
    }
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    char text[MAVLINK_MSG_STATUSTEXT_FIELD_TEXT_LEN];
    copy_label(text, sizeof(text),
               resumed ? "payload stream rule resumed"
                       : "payload stream rule suspended");
    mavlink_msg_statustext_pack(pm->cfg->system_id, pm->cfg->component_id,
                                &out->msgs[out->count++],
                                resumed ? MAV_SEVERITY_INFO
                                        : MAV_SEVERITY_WARNING,
                                text, 0, 0);
    pm->capacity_text_sent = true;
    pm->last_capacity_text_usec = now_usec;
}

/* "If the link's capacity falls, the Payload Manager keeps its reserve and
 * suspends whole rules until the schedule fits, broader wildcards before
 * narrower rules and the most recently installed first among equals. A
 * suspended rule resumes only when its whole reservation fits, and the
 * Payload Manager sends a rate-limited STATUSTEXT when a rule is suspended
 * or resumed." (Querying and Streaming Reports)
 *
 * Runs on every tick, so a fall in the configured capacity (the row behind
 * the same pointer moves, the way the Replenishment epoch moves) suspends
 * on the next tick and a recovery resumes on the next, with no command in
 * sight. Suspension takes whole rules, never partial records, and a
 * suspended rule schedules nothing: the records only it covered go quiet
 * while rules that name their own records keep streaming. A resumed rule
 * re-observes at once — its last observation is as stale as the pause. */
static void pm_run_capacity(struct payload_manager *pm, uint64_t now_usec,
                            struct pm_emit *out)
{
    for (;;) {
        if (pm_schedule_load_mfps(pm, NULL, 0) <= pm_link_budget_mfps(pm)) {
            break;
        }
        int victim = -1;
        uint8_t victim_breadth = 0;
        uint64_t victim_seq = 0;
        for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
            const struct pm_stream_rule *rule = &pm->rules[i];
            if (!rule_schedules(pm, rule)) {
                continue; /* nothing charged here to take away */
            }
            uint8_t breadth = pm_capacity_rule_breadth(rule->sel.message_id,
                                                       &rule->sel);
            if (victim < 0 || breadth > victim_breadth ||
                (breadth == victim_breadth &&
                 rule->install_seq > victim_seq)) {
                victim = i;
                victim_breadth = breadth;
                victim_seq = rule->install_seq;
            }
        }
        if (victim < 0) {
            break; /* nothing left that carries charge */
        }
        pm->rules[victim].suspended = true;
        emit_capacity_status_text(pm, false, now_usec, out);
    }

    /* Resume in the reverse of the suspension order: narrowest first,
     * oldest first among equals — and only a rule whose whole reservation
     * fits inside the budget comes back. */
    for (;;) {
        int pick = -1;
        uint8_t pick_breadth = 0;
        uint64_t pick_seq = 0;
        for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
            const struct pm_stream_rule *rule = &pm->rules[i];
            if (!rule->in_use || !rule->suspended ||
                rule_interval_usec(pm, rule) == 0) {
                continue;
            }
            uint8_t breadth = pm_capacity_rule_breadth(rule->sel.message_id,
                                                       &rule->sel);
            if (pick < 0 || breadth < pick_breadth ||
                (breadth == pick_breadth && rule->install_seq < pick_seq)) {
                pick = i;
                pick_breadth = breadth;
                pick_seq = rule->install_seq;
            }
        }
        if (pick < 0) {
            break;
        }
        pm->rules[pick].suspended = false;
        if (pm_schedule_load_mfps(pm, NULL, 0) <= pm_link_budget_mfps(pm)) {
            emit_capacity_status_text(pm, true, now_usec, out);
            continue;
        }
        pm->rules[pick].suspended = true; /* the whole reservation still does not fit */
        break;
    }
}

static void handle_set_message_interval(struct payload_manager *pm,
                                        const mavlink_message_t *msg,
                                        uint64_t now_usec, struct pm_emit *out)
{
    mavlink_command_long_t cmd;
    mavlink_msg_command_long_decode(msg, &cmd);

    uint32_t message_id = message_id_param(cmd.param1);
    if (pm_stream_kind_of(message_id) < 0) {
        emit_command_ack(pm, cmd.command, MAV_RESULT_UNSUPPORTED,
                         msg->sysid, msg->compid, out);
        return;
    }

    /* Command Results: a selector or the interval being non-finite,
     * fractional, reserved or out of range, or the unused parameter 6 left at
     * neither the permitted zero nor NaN, or the Response target (parameter 7)
     * left at anything but zero, is DENIED and changes nothing. */
    if (!interval_param_is_valid(cmd.param2) ||
        !selector_param_is_valid(cmd.param3) ||
        !selector_param_is_valid(cmd.param4) ||
        !selector_param_is_valid(cmd.param5) ||
        !unused_param_is_clear(cmd.param6) ||
        !param_is_zero(cmd.param7)) {
        emit_command_ack(pm, cmd.command, MAV_RESULT_DENIED,
                         msg->sysid, msg->compid, out);
        return;
    }

    int32_t interval = interval_param(cmd.param2);
    struct pm_selector_tuple sel = {
        .message_id = message_id,
        .payload_selector = selector_param(cmd.param3),
        .function_selector = selector_param(cmd.param4),
        .record_selector = selector_param(cmd.param5),
    };

    struct pm_stream_rule *rule = find_stream_rule(pm, &sel);
    if (interval < 0) {
        /* Removal takes out the identical rule and answers accepted even when
         * that rule is already absent or its target has gone. */
        if (rule != NULL) {
            rule->in_use = false;
        }
    } else {
        /* A rate other than -1 naming a payload, function or record that
         * does not exist is FAILED and changes nothing (Command Results).
         * §6's PAYLOAD_RESOURCE wildcard is a pull-only deviation: a rule
         * tuple naming a foreign resource_id names no record here and is
         * FAILED, so the rule table only ever holds rules that can fire. */
        if (!selectors_name_existing(pm, message_id, &sel, now_usec)) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_FAILED,
                             msg->sysid, msg->compid, out);
            return;
        }
        /* "Before accepting a positive interval, the Payload Manager
         * computes the worst-case load of the whole schedule ... If the
         * load exceeds the budget, it answers
         * MAV_RESULT_TEMPORARILY_REJECTED and leaves existing rules
         * unchanged" (Querying and Streaming Reports). The candidate is
         * charged in place of the rule with its tuple, and the load is per
         * record at the resolved interval, so a rule fully shadowed by a
         * shorter one over the same records is not the thing that trips
         * the budget. */
        if (pm_schedule_load_mfps(pm, &sel, (uint32_t)interval) >
            pm_link_budget_mfps(pm)) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_TEMPORARILY_REJECTED,
                             msg->sysid, msg->compid, out);
            return;
        }
        if (rule != NULL) {
            rule->interval_usec = (uint32_t)interval;
            rule->last_emitted_usec = now_usec;
            /* A reinstall is a fresh install for the suspension order, and
             * the re-installed rule takes its place back in the schedule. */
            rule->install_seq = ++pm->next_rule_install_seq;
            rule->suspended = false;
        } else {
            rule = claim_stream_rule(pm);
            if (rule == NULL) {
                /* The table itself is a capacity: full means full, and the
                 * answer is the same temporary refusal with nothing
                 * evicted. */
                emit_command_ack(pm, cmd.command,
                                 MAV_RESULT_TEMPORARILY_REJECTED,
                                 msg->sysid, msg->compid, out);
                return;
            }
            rule->in_use = true;
            rule->sel = sel;
            rule->interval_usec = (uint32_t)interval;
            rule->last_emitted_usec = now_usec;
            rule->install_seq = ++pm->next_rule_install_seq;
            rule->suspended = false;
        }
    }

    emit_command_ack(pm, cmd.command, MAV_RESULT_ACCEPTED,
                     msg->sysid, msg->compid, out);
}

/* The reports due under one rule now, each a new observation with its own
 * report_sequence and observation time. The route table dispatches on the
 * rule's message id; an unscheduled report is broadcast, so the catalogue
 * route gets requester and target 0. A Function whose renewal already put
 * this exact state report on the wire this tick (bit set in renewed_mask)
 * gets no second identical copy: the rule takes the renewal's report as its
 * scheduled observation. Where the rule shares a record with a shorter rule,
 * the route holds the record back: the shorter rule's own visit emits it. */
static void emit_rule_reports(struct payload_manager *pm,
                              const struct pm_stream_rule *rule,
                              uint64_t now_usec, uint8_t renewed_mask,
                              struct pm_emit *out)
{
    const struct pm_report_route *route =
        pm_report_route_for(rule->sel.message_id);
    if (route == NULL) {
        return; /* the rule names no report this manager produces */
    }
    route->emit(pm, &rule->sel, now_usec, renewed_mask, 0, 0, out);
}

/* What a rule schedules at: the interval the client installed, or this payload
 * type's default for that report when the client restored the default. */
static uint32_t rule_interval_usec(const struct payload_manager *pm,
                                   const struct pm_stream_rule *rule)
{
    if (rule->interval_usec != 0) {
        return rule->interval_usec;
    }
    return pm->cfg->default_interval_usec[pm_stream_kind_of(rule->sel.message_id)];
}

static void emit_scheduled_reports(struct payload_manager *pm, uint64_t now_usec,
                                   uint8_t renewed_mask, struct pm_emit *out)
{
    for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
        struct pm_stream_rule *rule = &pm->rules[i];
        if (!rule->in_use || rule->suspended) {
            continue; /* a suspended rule emits nothing: whole-rule suspension */
        }
        uint32_t interval = rule_interval_usec(pm, rule);
        if (interval == 0) {
            continue; /* the default for this report is unsolicited */
        }
        if ((now_usec - rule->last_emitted_usec) < interval) {
            continue;
        }
        /* The schedule advances whether the rule's own copy went out, the
         * renewal's copy answered for it, or a shorter rule already schedules
         * every record this one selects, so none of those shifts the rule's
         * rhythm — and a rule that was shadowed falls back cleanly when the
         * shorter rule goes. */
        rule->last_emitted_usec = now_usec;
        /* The rule visits the records its selectors name; each record goes
         * out only for the one rule that schedules it, so where several rules
         * match one record the shortest interval wins and the record has one
         * schedule (Querying and Streaming Reports). */
        pm->pass_rule = rule;
        emit_rule_reports(pm, rule, now_usec, renewed_mask, out);
        pm->pass_rule = NULL;
    }
}

static bool command_for_this_manager(const struct payload_manager *pm,
                                     uint8_t target_system,
                                     uint8_t target_component)
{
    if (target_system != 0 && target_system != pm->cfg->system_id) {
        return false;
    }
    if (target_component != 0 && target_component != pm->cfg->component_id) {
        return false;
    }
    return true;
}

static bool command_is_known(uint16_t command)
{
    return command == MAV_CMD_REQUEST_MESSAGE ||
           command == MAV_CMD_SET_MESSAGE_INTERVAL;
}

/* Only the long carrier is accepted here, so a command the manager knows but
 * cannot carry still gets an answer: the defined long-only result, which lets
 * the client retry once and move on. A command it does not know at all is
 * unsupported whichever carrier brought it. */
static void handle_command_int(const struct payload_manager *pm,
                               const mavlink_message_t *msg, struct pm_emit *out)
{
    mavlink_command_int_t cmd;
    mavlink_msg_command_int_decode(msg, &cmd);

    if (!command_for_this_manager(pm, cmd.target_system, cmd.target_component)) {
        return;
    }
    emit_command_ack(pm, cmd.command,
                     command_is_known(cmd.command) ? MAV_RESULT_COMMAND_LONG_ONLY
                                                   : MAV_RESULT_UNSUPPORTED,
                     msg->sysid, msg->compid, out);
}

static void handle_command_long(struct payload_manager *pm,
                                const mavlink_message_t *msg, uint64_t now_usec,
                                struct pm_emit *out)
{
    mavlink_command_long_t cmd;
    mavlink_msg_command_long_decode(msg, &cmd);

    if (!command_for_this_manager(pm, cmd.target_system, cmd.target_component)) {
        return;
    }

    if (cmd.command == MAV_CMD_SET_MESSAGE_INTERVAL) {
        handle_set_message_interval(pm, msg, now_usec, out);
        return;
    }

    if (cmd.command == MAV_CMD_REQUEST_MESSAGE) {
        /* Read against the selector table: the spares a query leaves unused are
         * zero, which is stricter than the interval command's parameter 6, and
         * keeps every float-to-integer conversion defined. */
        uint32_t requested = message_id_param(cmd.param1);
        struct pm_selector_tuple sel = {
            .message_id = requested,
            .payload_selector = selector_param(cmd.param2),
            .function_selector = selector_param(cmd.param3),
            /* The record selector sits at parameter 4 for the one-shot
             * reading, one place left of the interval command's parameter 5:
             * inhibit_id or measurement_id, whichever the named message
             * carries, zero wildcard. */
            .record_selector = selector_param(cmd.param4),
        };
        const struct pm_report_route *route = pm_report_route_for(requested);

        if (requested == MAVLINK_MSG_ID_COMPONENT_METADATA) {
            /* The component-metadata exchange (issue #35): a request for
             * COMPONENT_METADATA is answered with the URI and CRC32 of the
             * general metadata file, which lists the served catalogue; the
             * file itself is fetched from this manager over FTP. The query
             * has no selector level to narrow here, so parameters 2 through
             * 7 must all be zero, as for any other query's spares: a
             * non-zero one is DENIED and sends nothing. */
            if (param_is_zero(cmd.param2) && param_is_zero(cmd.param3) &&
                param_is_zero(cmd.param4) && param_is_zero(cmd.param5) &&
                param_is_zero(cmd.param6) && param_is_zero(cmd.param7)) {
                emit_command_ack(pm, cmd.command, MAV_RESULT_ACCEPTED,
                                 msg->sysid, msg->compid, out);
                if (out->count < PM_MAX_EMIT) {
                    mavlink_msg_component_metadata_pack(
                        pm->cfg->system_id, pm->cfg->component_id,
                        &out->msgs[out->count++],
                        (uint32_t)(now_usec / 1000ULL), pm->metadata_crc32,
                        PM_METADATA_URI);
                }
            } else {
                emit_command_ack(pm, cmd.command, MAV_RESULT_DENIED,
                                 msg->sysid, msg->compid, out);
            }
            return;
        }
        if (route == NULL) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_UNSUPPORTED,
                             msg->sysid, msg->compid, out);
            return;
        }
        /* Command Results: a selector that is non-finite, fractional,
         * reserved or out of range, or an unused parameter left at neither
         * the permitted value nor (where the command allows it) NaN, is DENIED
         * and sends nothing. For MAV_CMD_REQUEST_MESSAGE the spare parameters
         * 5 and 6 are fixed at zero — the table grants no NaN to a query's
         * spares — and the Response target (parameter 7) is fixed at zero too.
         * The catalogue status carries its correlation key in parameters 4 and
         * 5 instead of the record selector and the spare parameter, so those
         * two are not checked here. */
        bool catalogue_status =
            requested == MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS;
        uint32_t catalogue_request_id = 0;
        uint32_t catalogue_session_id = 0;
        bool catalogue_key_ok =
            catalogue_key_param(cmd.param4, &catalogue_request_id) &&
            catalogue_key_param(cmd.param5, &catalogue_session_id);
        if (!selector_param_is_valid(cmd.param2) ||
            !selector_param_is_valid(cmd.param3) ||
            !(catalogue_status || selector_param_is_valid(cmd.param4)) ||
            !(catalogue_status || param_is_zero(cmd.param5)) ||
            (catalogue_status && !catalogue_key_ok) ||
            !param_is_zero(cmd.param6) ||
            !param_is_zero(cmd.param7)) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_DENIED,
                             msg->sysid, msg->compid, out);
            return;
        }
        /* A one-shot pool pull is payload-level: this manager has never
         * filtered it by resource id, so its record selector reads as the
         * wildcard here and only here — §6's one known deviation, applied
         * before the existence check so a pull naming a foreign
         * resource_id answers its pool rather than FAILED. */
        if (route->message_id == MAVLINK_MSG_ID_PAYLOAD_RESOURCE) {
            sel.record_selector = 0;
        }
        /* A query naming a payload, function or record that does not exist
         * is FAILED and sends nothing (Command Results). */
        if (!selectors_name_existing(pm, requested, &sel, now_usec)) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_FAILED,
                             msg->sysid, msg->compid, out);
            return;
        }

        /* "One-shot replies to MAV_CMD_REQUEST_MESSAGE use only the budget
         * that the schedule leaves spare, never the reserve. Before
         * accepting a query, the Payload Manager checks that its replies,
         * counted at the current matching inventory together with replies
         * already queued, fit in that spare budget within a reply window
         * the output path configures ... If they do not fit, it answers
         * MAV_RESULT_TEMPORARILY_REJECTED and sends nothing" (Querying and
         * Streaming Reports). The provisional emit counts the replies at
         * the current matching inventory exactly; the roll-back keeps the
         * promise that nothing is sent. The seam drains after every entry
         * point, so no replies from an earlier command are queued. The
         * catalogue status is the documented exception: a single frame of
         * protocol traffic, carried by the reserve. */
        uint8_t reply_first = out->count;
        /* The catalogue status carries the request's correlation key; every
         * other pull leaves it 0. emit_catalogue_status consumes it. */
        pm->catalogue_request_id = catalogue_status ? catalogue_request_id : 0;
        pm->catalogue_session_id = catalogue_status ? catalogue_session_id : 0;
        route->emit(pm, &sel, now_usec, 0, msg->sysid, msg->compid, out);
        if (!catalogue_status) {
            uint64_t load_mfps = pm_schedule_load_mfps(pm, NULL, 0);
            uint64_t budget_mfps = pm_link_budget_mfps(pm);
            uint64_t spare_mfps = budget_mfps > load_mfps
                                      ? budget_mfps - load_mfps : 0;
            uint64_t window_usec = pm->cfg->bench_link_reply_window_usec != 0
                                       ? pm->cfg->bench_link_reply_window_usec
                                       : 2000000ULL;
            uint64_t replies = (uint64_t)(out->count - reply_first);
            uint64_t demand_mfps =
                (replies * 1000000000ULL + window_usec - 1ULL) / window_usec;
            if (demand_mfps > spare_mfps) {
                out->count = reply_first; /* nothing is sent */
                emit_command_ack(pm, cmd.command,
                                 MAV_RESULT_TEMPORARILY_REJECTED,
                                 msg->sysid, msg->compid, out);
                return;
            }
        }
        emit_command_ack(pm, cmd.command, MAV_RESULT_ACCEPTED,
                         msg->sysid, msg->compid, out);
    } else {
        emit_command_ack(pm, cmd.command, MAV_RESULT_UNSUPPORTED,
                         msg->sysid, msg->compid, out);
    }
}

bool payload_manager_accept_unsigned(const struct payload_manager *pm,
                                     uint32_t msgid)
{
    /* One switch for both directions: unsigned inbound is dropped only
     * while signing is on, and then only outside the signing setup, so a
     * receiver can never silently discard the only traffic the bench
     * produces. */
    return !pm->cfg->signing_enabled || msgid == MAVLINK_MSG_ID_SETUP_SIGNING;
}

/* Defined with the operation records below: ends the Activation runs whose
 * time is up, answering each recorded request and reporting its Function.
 * Returns the mask of Functions whose state report it just emitted, so the
 * renewal and scheduled passes treat it as this tick's copy. */
static uint8_t pm_advance_activations(struct payload_manager *pm, uint64_t now_usec,
                                      struct pm_emit *out);

/* ---- A Self-activating Function acts without a request ----
 *
 * § Operations: "For a function whose PAYLOAD_CAPABILITY_FLAGS include
 * SELF_ACTIVATING, PAYLOAD_STATE.self_activation says whether it may activate
 * without a further request in its current state", and PAYLOAD_ACTIVATION_STATE
 * (ARMED) that a function advertising the flag "may activate from this state
 * without a further request while PAYLOAD_STATE.self_activation is not
 * DISABLED". The capability therefore describes an act nobody asked for, and
 * the *Operations* change-source clause says who owns the report of it:
 * PAYLOAD_CHANGE_SOURCE_FUNCTION — "The function started the change by itself,
 * for example on a condition it detects ... and not in carrying out a request",
 * with the change requester pair 0 so no stale requester rides along.
 *
 * The act is an Activation in every respect except the request. It spends the
 * payload's Unit exactly as a granted ACTIVATE does and reports the pool
 * beside it; it opens the run on the Function's own `activation_duration_usec`,
 * so pm_advance_activations closes it on the first tick strictly later than the
 * end of that interval and reports the state it lands in, still under the
 * FUNCTION cause the act was noted with; it opens the Safe separation window,
 * because the store separated whichever of them asked for it; and it re-anchors
 * the renewal duty, so the new state is carried to the wire whether or not the
 * Client installed a rule.
 *
 * It is not an operation, so it creates no operation record and no
 * PAYLOAD_OPERATION_STATUS goes out for it: there is no key to answer. A
 * Function the fault has hold of does not act — the Fail-safe refuses new
 * operations, and an unrequested act is not an exception — and neither does one
 * whose pool has nothing left to spend, which is the same refusal a requested
 * Activation gets; its wait stays running so a Replenishment puts it off to
 * work.
 *
 * Per ADR-0004 each Function acts in its own right: nothing here moves a second
 * Function, and the one thing the act shares across the payload is the pool. */
static uint8_t pm_run_self_activations(struct payload_manager *pm, uint64_t now_usec,
                                       struct pm_emit *out)
{
    uint8_t reported_mask = 0;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        struct pm_function_state *st = &pm->functions[i];
        const struct pm_function_config *fn = &pm->cfg->functions[i];
        if (!self_activation_may_act(pm, i) || st->self_due_usec == 0) {
            continue;
        }
#if PGM_BENCH
        if (pm_fault_active(&pm->fault_state)) {
            continue;
        }
#endif
        if (function_advertises_resource(fn) && pm->pool.remaining_count == 0) {
            continue; /* nothing to spend: the act is refused as a request would be */
        }
        if (now_usec < st->self_due_usec) {
            continue;
        }
        if (function_advertises_resource(fn)) {
            uint32_t burst = fn->burst_size != 0 ? fn->burst_size : 1;
            uint32_t spend = burst < pm->pool.remaining_count ? burst
                                                              : pm->pool.remaining_count;
            pm->pool.remaining_count -= spend;
        }
        st->self_due_usec = 0;
        st->activation_state = PAYLOAD_ACTIVATION_STATE_ACTIVATING;
        st->activating_since_usec = now_usec;
        st->activating_until_usec =
            now_usec + pm_scaled_duration_usec(pm->cfg,
                                               fn->activation_duration_usec);
        st->cancel_pending = false;
        st->cancel_bound_answered = false;
        st->cancel_cancelling_reported = false;
        /* The Function is its own cause, and it names no requester: the Client
         * that armed it is not the one that set it off, and a report that kept
         * the arming's ids would blame it for a change it had nothing to do
         * with. */
        pm_note_change(pm, i, PAYLOAD_CHANGE_SOURCE_FUNCTION, 0, 0, now_usec);
        emit_payload_state(pm, i, now_usec, out);
        if (function_advertises_resource(fn)) {
            emit_payload_resource(pm, i, now_usec, out);
        }
        if (open_safe_separation(pm, now_usec)) {
            emit_inhibit_reports(pm, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER,
                                 now_usec, out);
        }
        renewal_on_change(pm, i, now_usec);
        reported_mask |= (uint8_t)(1u << i);
    }
    return reported_mask;
}

void payload_manager_tick(struct payload_manager *pm, uint64_t now_usec,
                          struct pm_emit *out)
{
    out->count = 0;
    /* Cleared at the top of every tick; the change reports below set their
     * records' bits as they go out, and the Renewal duty adds to the mask. */
    pm->reported_inhibit_mask = 0;
    pm_refresh_signing_clock(pm, now_usec);
    pm_refresh_replenishment(pm, now_usec);

    if ((now_usec - pm->last_heartbeat_usec) >= PM_HEARTBEAT_INTERVAL_USEC) {
        emit_heartbeat(pm, out);
        pm->last_heartbeat_usec = now_usec;
    }

    /* The Events interface's periodic sequence broadcast, on the reserve
     * beside the heartbeat, whenever this row binds events at all. */
    if (pm_row_sends_events(pm) &&
        (now_usec - pm->last_event_seq_usec) >= PM_EVENT_SEQUENCE_INTERVAL_USEC) {
        emit_current_event_sequence(pm, now_usec, out);
    }

#if PGM_BENCH
    /* A fault landing or clearing is a change on the health and availability
     * axes, so it runs before the reporting passes: any state report this tick
     * already carries the new reading, and the Functions it reported take that
     * copy as a due rule's scheduled observation too. */
    uint8_t reported_mask = pm_run_faults(pm, now_usec, out);
#else
    uint8_t reported_mask = 0; /* no apparatus, so no fault change to carry */
#endif

    /* Ordering settled at the merge: an ending Activation run reports first,
     * because its report is the first observation of the Function's new
     * ladder position and re-anchors the renewal duty; the renewal pass then
     * sends nothing second for that Function. A due PAYLOAD_STATE rule takes
     * either copy as its scheduled observation — one report on the wire. */
    reported_mask |= pm_advance_activations(pm, now_usec, out);
    /* A Function whose detection wait has run out acts here, after the runs
     * that ended and before the closing and the reporting passes: its report is
     * the first observation of the state it moved to and the single copy that
     * carries it, and the window it opens is open before anything else on this
     * tick reads the inhibit records. */
    reported_mask |= pm_run_self_activations(pm, now_usec, out);
    /* The Safe separation timer closes as a change before the scheduled
     * pass, so a rule due this same tick observes the closed record. */
    close_safe_separation(pm, now_usec, out);
    reported_mask |= emit_renewals(pm, now_usec, out);
    /* The inhibit records renew on the same duty and the same reserve, and
     * their bits join the ones the change reports above set, so a due rule
     * takes whichever copy went out first; a tick that sent neither leaves
     * the mask clear for the scheduled pass below. */
    pm->reported_inhibit_mask |= emit_inhibit_renewals(pm, now_usec, out);

    /* Capacity is checked against the configured numbers on every tick, so
     * a fall in the row's budget suspends on this tick and a recovery
     * resumes on it, each with its rate-limited STATUSTEXT. The renewals
     * above already ran: they ride the reserve and no suspension touches
     * them. The scheduled pass below sees the suspended set, so a rule that
     * just went under sends nothing this tick either. */
    pm_run_capacity(pm, now_usec, out);

    emit_scheduled_reports(pm, now_usec, reported_mask, out);
}

void payload_manager_select_function(struct payload_manager *pm,
                                     uint16_t function_id)
{
    pm->selected_function_id = function_id;
}

/* The capability a generic operation requires, 0 for an operation that is not
 * one of the generic set (PROFILE, an unrecognised value). The probe (NONE)
 * is answered before this lookup: step 6 refuses it, so no capability applies
 * to it. Never compare an operation value against a state or another
 * enum: the codewords collide. */
static uint32_t capability_for_operation(uint8_t operation)
{
    switch (operation) {
    case PAYLOAD_OPERATION_ARM:
        return PAYLOAD_CAPABILITY_FLAGS_ARM;
    case PAYLOAD_OPERATION_DISARM:
        return PAYLOAD_CAPABILITY_FLAGS_DISARM;
    case PAYLOAD_OPERATION_ACTIVATE:
        return PAYLOAD_CAPABILITY_FLAGS_ACTIVATE;
    case PAYLOAD_OPERATION_DEACTIVATE:
        return PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE;
    case PAYLOAD_OPERATION_RESET:
        return PAYLOAD_CAPABILITY_FLAGS_RESET;
    case PAYLOAD_OPERATION_RUN_SELF_TEST:
        return PAYLOAD_CAPABILITY_FLAGS_SELF_TEST;
    default:
        return 0;
    }
}

/* Whether ACTIVATE's lifecycle precondition is met (§ Lifecycle
 * Preconditions, checked at step 13): "Generic ACTIVATE ... on a function that
 * can report ARMED" is accepted while ARMED — "so no request arms and activates
 * it in one step" — and "on a function that cannot report ARMED" while
 * INACTIVE. A continuous Function that is already ACTIVE is not answered here:
 * that request is not a precondition failure but the "already in the state the
 * operation leads to" answer, handled with the request below. */
static bool activate_precondition_met(const struct pm_function_config *fn,
                                      uint8_t activation_state)
{
    if (activation_state == PAYLOAD_ACTIVATION_STATE_ARMED) {
        return true;
    }
    return activation_state == PAYLOAD_ACTIVATION_STATE_INACTIVE &&
           !function_can_be_armed(fn);
}

/* A generic stop is a DISARM or DEACTIVATE of a Function that does not
 * advertise PROTECTIVE (§ Stops): "A stop is a generic `DISARM` or
 * `DEACTIVATE`, or a `PROFILE` action whose `lifecycleEffect` is `disarm` or
 * `deactivate`, of a function that does not advertise `PROTECTIVE`." A
 * protective Function's DISARM/DEACTIVATE removes a protection and gets none
 * of the stop's exceptions, so it keeps the usual step-8 epoch check. This
 * helper stays the generic pair; the PROFILE stop beside it is the
 * classification's p.is_stop (issue #36), which carries the same PROTECTIVE
 * exclusion. */
static bool is_generic_stop(uint8_t operation, const struct pm_function_config *fn)
{
    if (operation != PAYLOAD_OPERATION_DISARM &&
        operation != PAYLOAD_OPERATION_DEACTIVATE) {
        return false;
    }
    return (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) == 0;
}

/* ---- PROFILE requests: resolution and the typed payload (issue #36) ----
 *
 * The stance on RFC 8785: the dialect demands the input be the canonical
 * serialisation of a value that conforms to the declared schema, and the
 * output be one the manager reports. The output side is canonical by
 * construction here — the manager serialises every value itself. The input
 * side is checked by the grammar the bound schemas make possible (below). */

/* The profile entry that declares the action_id or property_id the request
 * names — action requests look among the action entries, property requests
 * among the property entries. Step 10 uses this as "finds the profile that
 * declares action_id or property_id" (one profile is bound per Function, so
 * the declaring profile is the bound one), and step 11 to check the binding
 * against the entry. NULL when nothing declares it. */
static const struct pm_profile_entry *profile_declaring(
    const struct pm_function_config *fn, bool property_request, uint16_t id)
{
    if (fn == NULL || fn->profile_id == NULL) {
        return NULL;
    }
    for (uint8_t i = 0; i < fn->profile_entry_count; i++) {
        const struct pm_profile_entry *pe = &fn->profile_entries[i];
        if (pe->item == PM_PROFILE_ITEM_EVENT) {
            continue; /* a bound eventId is no PROFILE request id (issue #33) */
        }
        if ((pe->item == PM_PROFILE_ITEM_ACTION) == property_request) {
            continue; /* an action id cannot name a property, nor the reverse */
        }
        if (pe->id == id) {
            return pe;
        }
    }
    return NULL;
}

/* Whether the input bytes are the RFC 8785 serialisation of one integer
 * within the declared range — the whole of step 12 for the properties bound
 * here, whose effective value schema is `integer` with minimum and maximum.
 * A canonical integer is '-'? digits, no leading zero (and not "-0", whose
 * canonical form is "0"): no whitespace, no '+', no fraction or exponent —
 * "1.0" decodes to the value but is not its canonical form, so it gets
 * INVALID_INPUT like anything else that is not the serialisation.
 * shortcut: complete only for the integer scalars bound; binding a string,
 * number, enum or object property, or any action inputSchema, needs a full
 * RFC 8785 canonical-input validator, when upgrade this grammar. */
static bool canonical_int_value(const uint8_t *input, uint8_t len,
                                int32_t minimum, int32_t maximum,
                                int32_t *value)
{
    if (len == 0 || len > 11) {
        return false;
    }
    uint8_t i = 0;
    const bool negative = (input[0] == '-');
    if (negative) {
        i = 1;
    }
    if (i == len || input[i] < '0' || input[i] > '9') {
        return false;
    }
    if (input[i] == '0' && len - i > 1) {
        return false;
    }
    int64_t v = 0;
    for (; i < len; i++) {
        if (input[i] < '0' || input[i] > '9') {
            return false;
        }
        v = v * 10 + (input[i] - '0');
        if (v > 2147483648LL) {
            return false; /* beyond any int32 range, so beyond any bound */
        }
    }
    if (negative) {
        v = -v;
        if (v == 0) {
            return false; /* "-0": the canonical form is "0" */
        }
    }
    if (v < minimum || v > maximum) {
        return false;
    }
    *value = (int32_t)v;
    return true;
}

/* The RFC 8785 serialisation of an integer, which for these values is the
 * plain digits. Returns the byte count (an int32 needs at most 11). */
static uint8_t canonical_json_int(int32_t value, uint8_t *out)
{
    int n = snprintf((char *)out, 12, "%ld", (long)value);
    return (n > 0 && n <= 11) ? (uint8_t)n : 0;
}

/* The RFC 8785 serialisation of a string: quoted, with only the escapes the
 * RFC requires — the quotation mark, the reverse solidus, and the control
 * characters below 0x20. Returns the byte count, or 0 when the form does
 * not fit the 64-byte field: "reading one is reported as OUTPUT_TOO_LARGE",
 * not truncated. shortcut: valid UTF-8 in, as every row value is; a row
 * that carries bytes needing UTF-8 validation would upgrade this. */
static uint8_t canonical_json_str(const char *s, uint8_t *out)
{
    static const char hex[] = "0123456789abcdef";
    uint8_t scratch[70];
    size_t o = 0;
    scratch[o++] = '"';
    for (; *s != '\0'; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            scratch[o++] = '\\';
            scratch[o++] = c;
        } else if (c == '\b' || c == '\f' || c == '\n' || c == '\r' ||
                   c == '\t') {
            scratch[o++] = '\\';
            scratch[o++] = (c == '\b') ? 'b' : (c == '\f') ? 'f'
                            : (c == '\n') ? 'n'
                            : (c == '\r') ? 'r'
                                          : 't';
        } else if (c < 0x20) {
            scratch[o++] = '\\';
            scratch[o++] = 'u';
            scratch[o++] = '0';
            scratch[o++] = '0';
            scratch[o++] = hex[c >> 4];
            scratch[o++] = hex[c & 0xf];
        } else {
            scratch[o++] = c;
        }
        if (o > 63) {
            return 0; /* with the closing quote it passes 64 bytes */
        }
    }
    scratch[o++] = '"';
    memcpy(out, scratch, o);
    return (uint8_t)o;
}

/* Everything § Processing Order has to say about one PROFILE request, as
 * verdicts the chain in handle_operation_request fires at each step's place
 * — "answers at the first check that fails" is what that placement is for.
 * A request that survives them all carries the resolved entry and its role:
 * read, write, or action, the action's effect then runs the chain's generic
 * branches exactly as its generic twin would. */
struct pm_profile_request {
    bool is_profile;
    bool bad_structure;    /* step 6; structure_result names the result */
    uint16_t structure_result;
    bool mismatch;         /* step 10: PROFILE_MISMATCH */
    bool unresolved;       /* step 11: UNKNOWN_ACTION */
    bool bad_input;        /* step 12: INVALID_INPUT */
    bool read;             /* a property read: nonzero property_id, no input */
    bool write;            /* a property write, with the validated value */
    bool action;
    bool is_stop;          /* § Stops: a disarm/deactivate effect under the
                            * current descriptor — the step-9 exception, and
                            * the step-8 check stays usual for it */
    uint8_t effect;        /* the generic operation the action mirrors, 0 none */
    int32_t write_value;
    const struct pm_profile_entry *entry;
};

static void profile_request_classify(
    const struct payload_manager *pm, const struct pm_function_config *fn,
    const mavlink_payload_operation_request_t *req,
    struct pm_profile_request *p)
{
    memset(p, 0, sizeof(*p));
    p->is_profile = (req->operation == PAYLOAD_OPERATION_PROFILE);
    if (!p->is_profile) {
        return;
    }
    /* Step 6: "For PROFILE, UNKNOWN_ACTION when action_id and property_id
     * are both zero or both nonzero or binding_id is 0, and INVALID_INPUT
     * when input_len exceeds 64." */
    if ((req->action_id == 0) == (req->property_id == 0) ||
        req->binding_id == 0) {
        p->bad_structure = true;
        p->structure_result = PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION;
        return;
    }
    if (req->input_len > 64) {
        p->bad_structure = true;
        p->structure_result = PAYLOAD_OPERATION_RESULT_INVALID_INPUT;
        return;
    }
    const bool property_request = (req->property_id != 0);
    p->entry = profile_declaring(fn, property_request,
                                 property_request ? req->property_id
                                                  : req->action_id);
    /* Step 10: "PROFILE_MISMATCH when descriptor_revision is 0 or does not
     * match the function's current descriptor, or, for PROFILE, when
     * profile_version does not match" — the version of the profile that
     * declares the identifier. No bound profile declares it: there is no
     * profileVersion to compare, so step 10 passes and step 11 rejects. */
    const bool descriptor_named = (req->descriptor_revision != 0 &&
                                   req->descriptor_revision ==
                                       pm->descriptor_revision);
    p->mismatch = !descriptor_named ||
                  (p->entry != NULL && fn->profile_version != req->profile_version);
    if (p->entry == NULL) {
        p->unresolved = true;
        return;
    }
    if (!property_request) {
        /* Step 11 for an action: the matched action must declare the
         * requested binding_id as its payload-operation binding. */
        if (req->binding_id != p->entry->binding_id) {
            p->unresolved = true;
            return;
        }
        p->action = true;
        p->effect = p->entry->lifecycle_effect;
        /* § Stops again: a stop is a disarm or deactivate "of a function
         * that does not advertise PROTECTIVE" — the exclusion holds of the
         * profile form too, so a protective row's deactivate-effect action
         * gets none of the stop exceptions. Latent today: no bound Function
         * advertises PROTECTIVE. */
        p->is_stop =
            descriptor_named &&
            (p->entry->lifecycle_effect == PAYLOAD_OPERATION_DISARM ||
             p->entry->lifecycle_effect == PAYLOAD_OPERATION_DEACTIVATE) &&
            (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) == 0;
        /* Step 12: no action on the rows declares an inputSchema, so a
         * carried input "does not validate". */
        p->bad_input = (req->input_len != 0);
        return;
    }
    if (req->input_len == 0) {
        /* A property read: "a write always carries at least one byte of
         * input". The binding named must be the property's read-role one —
         * a binding whose role does not match the request is step 11's
         * UNKNOWN_ACTION. */
        p->read = (req->binding_id == p->entry->binding_id);
        p->unresolved = !p->read;
        return;
    }
    /* A property write: one asked of a read-only property, or on a binding
     * that is not the property's write-role one, "is a binding whose role
     * the property does not declare" — step 11 again. */
    if (p->entry->item == PM_PROFILE_ITEM_STR_READ ||
        req->binding_id != p->entry->write_binding_id) {
        p->unresolved = true;
        return;
    }
    p->write = true;
    p->bad_input = !canonical_int_value(req->input, req->input_len,
                                        p->entry->minimum, p->entry->maximum,
                                        &p->write_value);
}

/* The step-5 control exemption for a stop, classified as § Processing Order
 * defines before step 4: "A generic DISARM or DEACTIVATE is a stop, unless the
 * function exists and advertises PROTECTIVE." § Operator Control keeps a stop,
 * a cancel and a property read out of control: "Stops, cancels, and profile
 * property reads ... are never rejected for control." A cancel is a separate
 * message this step does not reach; the PROFILE forms of a stop and a property
 * read are exempted beside this one, from the classification p carries
 * (issue #36) — this helper stays the generic pair it was.
 * A DISARM or DEACTIVATE naming no function is a stop on this reading too — the
 * function does not exist, so it cannot advertise PROTECTIVE. */
static bool is_control_exempt_stop(uint8_t operation,
                                   const struct pm_function_config *fn)
{
    if (operation != PAYLOAD_OPERATION_DISARM &&
        operation != PAYLOAD_OPERATION_DEACTIVATE) {
        return false;
    }
    return fn == NULL ||
           (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) == 0;
}

/* The special controlled operations § Operator Control reserves to gcs_main in
 * multi-owner mode: "a generic ARM or ACTIVATE, an action that arms or
 * activates, and a disarm or deactivate of a protective function, generic or
 * by an action." This helper decides the generic half; the action half rides on
 * the classification (issue #36) beside the call in request_not_in_control. */
static bool is_special_controlled_operation(uint8_t operation,
                                            const struct pm_function_config *fn)
{
    if (operation == PAYLOAD_OPERATION_ARM ||
        operation == PAYLOAD_OPERATION_ACTIVATE) {
        return true;
    }
    return (operation == PAYLOAD_OPERATION_DISARM ||
            operation == PAYLOAD_OPERATION_DEACTIVATE) &&
           fn != NULL &&
           (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) != 0;
}

/* Whether step 5 refuses the request NOT_IN_CONTROL (§ Operator Control). The
 * manager applies the protocol only once the system manager's CONTROL_STATUS
 * arrives, so while none has (control_active false) it is permissive and never
 * refuses — the behaviour a bench that sends no CONTROL_STATUS depends on. A
 * requester in the manager's own system is never refused for control. A stop —
 * generic or by an action — and a profile property read are never refused,
 * exactly as the classification p classifies them. While gcs_main is 0 "no GCS
 * is in control, and only stops, cancels, and property reads are accepted from
 * other systems," so every other request is refused. Otherwise the requester
 * must be named by gcs_main, or by
 * gcs_secondary for an operation that is not special: "only gcs_main may
 * perform special controlled operations." */
static bool request_not_in_control(const struct payload_manager *pm,
                                   uint8_t requester_system_id,
                                   uint8_t operation,
                                   const struct pm_function_config *fn,
                                   const struct pm_profile_request *p)
{
    if (!pm->control_active ||
        requester_system_id == pm->cfg->system_id ||
        is_control_exempt_stop(operation, fn) ||
        p->is_stop || p->read) {
        return false;
    }
    if (pm->control_gcs_main == 0) {
        return true;
    }
    if (requester_system_id == pm->control_gcs_main) {
        return false;
    }
    bool in_secondary = false;
    for (uint8_t i = 0; i < PM_CONTROL_STATUS_SECONDARY; i++) {
        if (pm->control_gcs_secondary[i] == requester_system_id) {
            in_secondary = true;
            break;
        }
    }
    if (!in_secondary) {
        return true;
    }
    if (is_special_controlled_operation(operation, fn)) {
        return true;
    }
    /* The action half of the special-controlled set (issue #36): "an action
     * that arms or activates, and a disarm or deactivate of a protective
     * function, generic or by an action" — a resolved PROFILE action is
     * reserved to gcs_main exactly as the generic operation its
     * lifecycleEffect names would be. */
    return p->action &&
           (p->effect == PAYLOAD_OPERATION_ARM ||
            p->effect == PAYLOAD_OPERATION_ACTIVATE ||
            ((p->effect == PAYLOAD_OPERATION_DISARM ||
              p->effect == PAYLOAD_OPERATION_DEACTIVATE) &&
             fn != NULL &&
             (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) != 0));
}

/* Whether a request's own freshness fields condemn it as EXPIRED (§ Processing
 * Order step 9: "EXPIRED when `request_time_usec` is 0, `time_basis` is
 * `UNKNOWN`, `valid_for_msec` is 0 or greater than 60000, or the request has
 * expired, is stamped later than the _Payload Manager_'s current time by more
 * than its tolerance for clock error, or its age cannot be evaluated", and §
 * Cancellation judges a cancel "as step 9 judges a request"). A generic stop
 * takes the step-9 exception § Stops gives it — "Rejected only when its
 * lifetime has demonstrably ended" — so a 0 stamp and an `UNKNOWN` basis, the
 * pair a requester with no clock estimate sends, leave its age unevaluated
 * rather than expired, and a lifetime over 60000 ms is clamped to 60000 rather
 * than refused; it must still be nonzero. This manager keeps no separate
 * clock-error tolerance, so a stamp in the future is not refused (a request
 * stamped at receipt, as the bench always sends, is never in the future
 * beyond zero). */
static bool request_is_expired(uint64_t request_time_usec, uint8_t time_basis,
                               uint32_t valid_for_msec, uint64_t now_usec,
                               bool is_stop)
{
    uint32_t lifetime_msec =
        is_stop && valid_for_msec > 60000u ? 60000u : valid_for_msec;
    if (lifetime_msec == 0 || lifetime_msec > 60000u) {
        return true;
    }
    if (request_time_usec == 0 || time_basis == PAYLOAD_TIME_BASIS_UNKNOWN) {
        return !is_stop;
    }
    return request_time_usec <= now_usec &&
           now_usec - request_time_usec >= (uint64_t)lifetime_msec * 1000ULL;
}

/* Index of a recorded request matching the duplicate key, or -1. */
static int8_t find_operation_record(const struct payload_manager *pm,
                                    uint8_t req_sys, uint8_t req_comp,
                                    uint32_t session, uint32_t request_id)
{
    for (uint8_t i = 0; i < PM_MAX_OPERATION_RECORDS; i++) {
        const struct pm_operation_record *r = &pm->operation_records[i];
        if (r->used && r->requester_system_id == req_sys &&
            r->requester_component_id == req_comp && r->session_id == session &&
            r->request_id == request_id) {
            return (int8_t)i;
        }
    }
    return -1;
}

/* Index of the record of this Function's Activation run in flight — the one
 * recorded ACCEPTED at the grant, EXECUTING inside the interval, or
 * CANCELLING while a cancellation the device has agreed to is being applied,
 * and not yet answered — or -1. One run at a time per Function: ACTIVATE is
 * refused while the Function is already ACTIVATING. CANCELLING is not final
 * (§ Cancellation: "A cancellation was accepted and is being applied. The
 * operation has not yet reached a final stage"), so the run it describes is
 * still the run in flight and the cancel duty, a later stop and an Instance
 * restart all have to find it. */
static int8_t find_running_activation(const struct payload_manager *pm,
                                      uint16_t function_id)
{
    for (uint8_t i = 0; i < PM_MAX_OPERATION_RECORDS; i++) {
        const struct pm_operation_record *r = &pm->operation_records[i];
        if (r->used && r->payload_id == pm->cfg->payload_id &&
            r->function_id == function_id &&
            (r->stage == PAYLOAD_OPERATION_STAGE_EXECUTING ||
             r->stage == PAYLOAD_OPERATION_STAGE_ACCEPTED ||
             r->stage == PAYLOAD_OPERATION_STAGE_CANCELLING)) {
            return (int8_t)i;
        }
    }
    return -1;
}

/* Whether the request's key is one the round-robin store dropped its outcome
 * for: still recognised, so a repeat is not run as a new request, but the
 * outcome is no longer held (Repeated Requests and Records). */
static bool released_key_known(const struct payload_manager *pm,
                               const mavlink_payload_operation_request_t *req)
{
    for (uint8_t i = 0; i < PM_MAX_RELEASED_KEYS; i++) {
        const struct pm_released_key *k = &pm->released_keys[i];
        if (k->used && k->requester_system_id == req->requester_system_id &&
            k->requester_component_id == req->requester_component_id &&
            k->session_id == req->session_id && k->request_id == req->request_id) {
            return true;
        }
    }
    return false;
}

/* Move a record's key to the released store so a later repeat is recognised
 * but finds no held outcome, when the round-robin reuses its slot. */
static void release_record_key(struct payload_manager *pm,
                               const struct pm_operation_record *rec)
{
    uint8_t slot = pm->next_released_key;
    struct pm_released_key *k = &pm->released_keys[slot];
    k->used = true;
    k->requester_system_id = rec->requester_system_id;
    k->requester_component_id = rec->requester_component_id;
    k->session_id = rec->session_id;
    k->request_id = rec->request_id;
    pm->next_released_key = (uint8_t)((slot + 1) % PM_MAX_RELEASED_KEYS);
}

/* Every field but the key and the descriptor fields the repeat must match for
 * the recorded outcome to be replayed: a descriptor_revision or
 * profile_version difference answers PROFILE_MISMATCH instead (checked before
 * this), and any difference here answers UNKNOWN + DUPLICATE (Repeated Requests
 * and Records). request_time_usec and time_basis are not compared — a resend
 * re-stamps when it left, so they differ on every genuine repeat — and input is
 * compared only over its first input_len bytes (all 64 when input_len exceeds
 * 64), exactly as the clause reads. */
static bool request_matches_record(const mavlink_payload_operation_request_t *req,
                                   const struct pm_operation_record *rec)
{
    uint8_t input_bytes = req->input_len > 64u ? 64u : req->input_len;
    return req->operation == rec->operation &&
           req->payload_id == rec->payload_id &&
           req->function_id == rec->function_id &&
           req->action_id == rec->action_id &&
           req->property_id == rec->property_id &&
           req->binding_id == rec->binding_id &&
           req->instance_epoch == rec->requested_instance_epoch &&
           req->valid_for_msec == rec->valid_for_msec &&
           req->input_len == rec->input_len &&
           memcmp(req->input, rec->input, input_bytes) == 0;
}

/* Emit a PAYLOAD_OPERATION_STATUS echoing the record's correlation keys. The
 * stage and result are passed so the same record answers a fresh request, a
 * duplicate (UNKNOWN/DUPLICATE) and a cancel (recorded outcome, cancel time).
 * The preemption fields ride with the recorded outcome: the message carries
 * preempting_system_id and preempting_component_id in its base block (wire
 * offsets 69 and 70, who sent the stop) and preempting_change_source as its
 * single extension (offset 135, the cause — REQUEST for a stop); left zero
 * they trim off the wire and a receiver reads them back as 0. */
static void emit_operation_status(const struct payload_manager *pm,
                                  const struct pm_operation_record *rec,
                                  uint8_t target_sys, uint8_t target_comp,
                                  uint64_t now_usec, uint64_t cancel_time_usec,
                                  uint8_t stage, uint16_t result,
                                  struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    mavlink_payload_operation_status_t s;
    memset(&s, 0, sizeof(s));
    s.result_time_usec = now_usec;
    s.requested_instance_epoch = rec->requested_instance_epoch;
    s.current_instance_epoch = pm->instance_epoch;
    s.cancel_time_usec = cancel_time_usec;
    s.request_id = rec->request_id;
    s.session_id = rec->session_id;
    s.descriptor_revision = rec->descriptor_revision;
    s.payload_id = rec->payload_id;
    s.function_id = rec->function_id;
    s.profile_version = rec->profile_version;
    s.action_id = rec->action_id;
    s.property_id = rec->property_id;
    s.binding_id = rec->binding_id;
    s.result = result;
    s.responder_system_id = pm->cfg->system_id;
    s.responder_component_id = pm->cfg->component_id;
    s.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    s.operation = rec->operation;
    s.stage = stage;
    s.progress_pct = 255; /* unknown / not applicable */
    /* The recorded canonical-JSON output rides only the stage/result pair
     * that defines it — a PROFILE request's COMPLETED with SUCCESS (the
     * field is "defined only" there) — so a replay of a finished read returns
     * the output as recorded, even after the property has been written again,
     * and OUTPUT_TOO_LARGE carries none. */
    if (stage == PAYLOAD_OPERATION_STAGE_COMPLETED &&
        result == PAYLOAD_OPERATION_RESULT_SUCCESS) {
        s.output_len = rec->output_len;
        memcpy(s.output, rec->output, rec->output_len);
    } else {
        s.output_len = 0;
    }
    s.target_system = target_sys;
    s.target_component = target_comp;
    s.requester_system_id = rec->requester_system_id;
    s.requester_component_id = rec->requester_component_id;
    s.preempting_system_id = rec->preempting_system_id;
    s.preempting_component_id = rec->preempting_component_id;
    s.preempting_change_source = rec->preempting_change_source;
    mavlink_msg_payload_operation_status_encode(pm->cfg->system_id,
                                                pm->cfg->component_id,
                                                &out->msgs[out->count++], &s);
}

static void handle_operation_request(struct payload_manager *pm,
                                     const mavlink_message_t *msg,
                                     uint64_t now_usec, struct pm_emit *out)
{
    mavlink_payload_operation_request_t req;
    mavlink_msg_payload_operation_request_decode(msg, &req);

    if (req.target_system != 0 && req.target_system != pm->cfg->system_id) {
        return;
    }
    if (req.target_component != 0 && req.target_component != pm->cfg->component_id) {
        return;
    }

    /* Processing Order step 3: "A request whose requester_system_id,
     * requester_component_id, or session_id is 0 gets no status, because no
     * status could be matched to it." The silence is deliberate and it outranks
     * every rejection below — a zero-keyed request is not even recorded, since
     * a request is recorded only once it passes steps 1 to 3 — so a Client
     * that sends one hears nothing whatever target or operation it names.
     * Step 2 (authentication) asks nothing of this device: one Client on the
     * Bench link, no Gateway, and the packet source is taken as the requester. */
    if (req.requester_system_id == 0 || req.requester_component_id == 0 ||
        req.session_id == 0) {
        return;
    }

    /* Which configured Function the request names, or -1 when none does. The
     * lookup answers here and the answer is spent below, at the steps 6/7
     * rejection: a Function that does not exist is a rejected request, not an
     * ignored one, and the rejection sits behind steps 1 to 5 (the repeat
     * rules first, so a repeat of a rejected unknown target is answered from
     * its record), not at the lookup. */
    int8_t fn_index = -1;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (pm->cfg->functions[i].function_id == req.function_id) {
            fn_index = i;
            break;
        }
    }

    /* Copy the correlation fields up front; a fresh request stores them and any
     * answer echoes them back unchanged. */
    struct pm_operation_record rec;
    memset(&rec, 0, sizeof(rec));
    rec.used = true;
    rec.requester_system_id = req.requester_system_id;
    rec.requester_component_id = req.requester_component_id;
    rec.session_id = req.session_id;
    rec.request_id = req.request_id;
    rec.operation = req.operation;
    rec.payload_id = req.payload_id;
    rec.function_id = req.function_id;
    rec.profile_version = req.profile_version;
    rec.action_id = req.action_id;
    rec.property_id = req.property_id;
    rec.binding_id = req.binding_id;
    rec.requested_instance_epoch = req.instance_epoch;
    rec.descriptor_revision = req.descriptor_revision;
    rec.valid_for_msec = req.valid_for_msec;
    rec.input_len = req.input_len;
    memcpy(rec.input, req.input, req.input_len > 64u ? 64u : req.input_len);

    /* Step 4: a request under the key of a request already recorded is answered
     * from the record and neither re-run nor re-checked (Repeated Requests and
     * Records), so the answer never contradicts the recorded request. */
    int8_t prior = find_operation_record(pm, req.requester_system_id,
                                         req.requester_component_id, req.session_id,
                                         req.request_id);
    if (prior >= 0) {
        const struct pm_operation_record *found = &pm->operation_records[prior];
        if (req.descriptor_revision != found->descriptor_revision ||
            req.profile_version != found->profile_version) {
            /* descriptor_revision or profile_version differs: REJECTED with
             * PROFILE_MISMATCH, under the repeat's own status key so it does
             * not match the recorded request's status. */
            emit_operation_status(pm, &rec, msg->sysid, msg->compid, now_usec, 0,
                                  PAYLOAD_OPERATION_STAGE_REJECTED,
                                  PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH, out);
        } else if (!request_matches_record(&req, found)) {
            /* A field other than the key and the descriptor differs. */
            emit_operation_status(pm, found, msg->sysid, msg->compid, now_usec, 0,
                                  PAYLOAD_OPERATION_STAGE_UNKNOWN,
                                  PAYLOAD_OPERATION_RESULT_DUPLICATE, out);
        } else if (found->result_time_usec == 0) {
            /* Every field matches but no status has been sent for the request
             * yet: replay its current (not yet final) stage at the replay time,
             * there being no recorded result time to age it with. */
            emit_operation_status(pm, found, msg->sysid, msg->compid, now_usec, 0,
                                  found->stage, found->result, out);
        } else {
            /* The recorded outcome — the current stage of a request still
             * running, the final stage and result of one that has finished —
             * carried at the time the manager originally produced it, so a
             * resend after a lost final status recovers the outcome without
             * re-running the operation. */
            emit_operation_status(pm, found, msg->sysid, msg->compid,
                                  found->result_time_usec, 0,
                                  found->stage, found->result, out);
        }
        return;
    }
    if (released_key_known(pm, &req)) {
        /* The key is still recognised but its outcome is no longer held:
         * UNKNOWN with DUPLICATE, and the repeat is not executed. */
        emit_operation_status(pm, &rec, msg->sysid, msg->compid, now_usec, 0,
                              PAYLOAD_OPERATION_STAGE_UNKNOWN,
                              PAYLOAD_OPERATION_RESULT_DUPLICATE, out);
        return;
    }

    /* st and fn name the addressed Function; when there is none they stay
     * NULL, and the steps 6/7 rejection below answers before either is
     * reached. */
    struct pm_function_state *st =
        fn_index >= 0 ? &pm->functions[fn_index] : NULL;
    const struct pm_function_config *fn =
        fn_index >= 0 ? &pm->cfg->functions[fn_index] : NULL;
    rec.target_system_id = msg->sysid;
    rec.target_component_id = msg->compid;

    /* The PROFILE verdicts, computed once and fired below at each step's
     * place in the chain (issue #36). */
    struct pm_profile_request p;
    profile_request_classify(pm, fn, &req, &p);

    /* Claim the record slot before the checks run and before anything is
     * executed, so the request is recorded as soon as it passes steps 1 to 3
     * whether or not a status ends up being sent for it (Processing Order step
     * 4). The key the round-robin reuses moves to the released store. */
    uint8_t record_slot = pm->next_operation_record;
    if (pm->operation_records[record_slot].used) {
        release_record_key(pm, &pm->operation_records[record_slot]);
    }
    rec.result_time_usec = 0; /* recorded, but no status sent yet */
    pm->operation_records[record_slot] = rec;
    pm->next_operation_record =
        (uint8_t)((record_slot + 1) % PM_MAX_OPERATION_RECORDS);

    /* A Function that draws on the pool cannot start an Activation run with
     * nothing to spend, whoever armed it and whatever the other Modes did.
     * With no Function named the steps 6/7 rejection below answers first and
     * there is nothing to read the pool for. */
    bool pool_dry = fn_index >= 0 && function_advertises_resource(fn) &&
                    pm->pool.remaining_count == 0;

    uint32_t needed = capability_for_operation(req.operation);
    /* A resolved profile action runs the same state machine as its generic
     * twin: "an action with lifecycleEffect activate, arm, disarm or
     * deactivate is reported exactly as the generic ACTIVATE, ARM, DISARM,
     * or DEACTIVATE operation would be for the advertised activation
     * pattern" (PAYLOAD_STATE). The chain below branches on this, not on the
     * request's own operation; the status still echoes PROFILE and the
     * request's ids. */
    const uint8_t eff_op = p.action ? p.effect : req.operation;
    uint8_t stage;
    uint16_t result;
    bool report_state = false;
    bool report_pool = false;
    bool report_inhibit = false;
    bool window_opened = false;

    if (request_not_in_control(pm, req.requester_system_id, req.operation, fn,
                               &p)) {
        /* Processing Order step 5: NOT_IN_CONTROL "when Operator Control does
         * not let it request the operation." The manager applies the
         * development.xml operator-control protocol only once the system
         * manager's CONTROL_STATUS has arrived, so a bench that never sends one
         * never sees this refusal (see request_not_in_control). The refusal
         * executes nothing — no state change, no Unit, no report — and the
         * record claimed at step 4 holds it, so a repeat of the refused request
         * answers the recorded refusal like any other. § Operator Control makes
         * a stop, a cancel and a property read exempt, and a requester in the
         * manager's own system is never refused. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL;
    } else if (req.operation == PAYLOAD_OPERATION_NONE) {
        /* The probe is a refusal, not a completion: § Processing Order step 6
         * — "Any other structurally invalid request is rejected: `UNSUPPORTED`
         * for operation `NONE` or an unrecognised operation" — and "Steps 5 to
         * 13 ... report stage `REJECTED`". § Instance Changes is why the Client
         * sends one anyway: the request "rejects without effect, so that the
         * status answering it names the current epoch". So nothing runs here:
         * no capability lookup, no state change, no Unit spent, no Inhibit
         * record touched, no window opened, and the status still carries
         * current_instance_epoch under the request's own key. One answer per
         * key: the record claimed above holds the refusal, so a repeat of the
         * probe is answered from it rather than re-checked. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNSUPPORTED;
    } else if (p.bad_structure) {
        /* Processing Order step 6 for PROFILE: a malformed profile request
         * is condemned by its shape — both or neither of action_id and
         * property_id, a zero binding_id, or input past 64 bytes — before
         * the target half of step 6 or step 7 reads whether the Function
         * exists at all. The refusal executes nothing. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = p.structure_result;
    } else if (needed != 0 && (req.profile_version != 0 || req.action_id != 0 ||
                               req.property_id != 0 || req.binding_id != 0)) {
        /* Processing Order step 6 for a generic operation (issue #48): "A
         * generic operation needs only PAYLOAD_INFO: operation names it, and
         * the profile fields are zero" (§ Operations) — one carrying a
         * nonzero profile_version, action_id, property_id or binding_id
         * claims a profile entry its operation never invoked, and step 6
         * condemns it `UNKNOWN_ACTION`, at the same place in the chain as
         * the malformed PROFILE request's shape: before the target half of
         * step 6 or step 7 reads whether the Function exists at all. A stop
         * carries no exception here — § Stops excepts it at steps 8 and 9,
         * not at the shape check. The refusal executes nothing and the
         * record claimed above holds it. needed != 0 keeps the check on
         * recognised generic operations: NONE answered above, PROFILE is
         * condemned by its own shape, and an unrecognised operation keeps
         * step 6's first answer, UNSUPPORTED, whatever ids it carries. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION;
    } else if (needed != 0 && req.input_len != 0) {
        /* Step 6's other generic half: input belongs to a profile action,
         * so a generic request carries none — "`INVALID_INPUT` when
         * `input_len` is nonzero". An empty object is two bytes, not zero,
         * so even "{}" at a generic operation is a refusal. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INVALID_INPUT;
    } else if (req.payload_id == 0 || req.payload_id != pm->cfg->payload_id ||
               req.function_id == 0 || fn_index < 0) {
        /* Processing Order steps 6 and 7: "Any other structurally invalid
         * request is rejected: ... `INVALID_TARGET` for `payload_id` or
         * `function_id` 0", then "`INVALID_TARGET` when the addressed payload
         * or function does not exist." This manager presents one Payload, so a
         * payload_id that is neither 0 nor this row's names a Payload that does
         * not exist, and a function_id with no table entry names a Function
         * that does not exist; the same result answers both halves and the
         * request's own ids. It sits here, not at the lookup above, because
         * steps 1 to 5 come first: a request that names someone else's target
         * is not ours to reject, a zero requester key gets no status at all, a
         * request under a recorded key goes to the repeat rules and answers its
         * recorded refusal rather than being re-checked, and authorisation and
         * operator control (steps 5, vacuous on this device: one Client, no
         * Gateway, nothing to authorise) precede a structural rejection. As a
         * step 6/7 rejection it outranks step 8: an unknown Function naming a
         * stale epoch reads `INVALID_TARGET`, and the probe stays a probe —
         * operation `NONE` answers `UNSUPPORTED` above this branch even when it
         * addresses function 0. The refusal executes nothing — no state
         * change, no Unit, no window, no report beside the status — and the
         * record claimed above holds it, so a repeat of the refused request is
         * answered from the record like any other recorded outcome. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INVALID_TARGET;
    } else if ((needed != 0 || p.is_profile) &&
               !is_generic_stop(req.operation, fn) &&
               (req.instance_epoch == 0 ||
                req.instance_epoch != pm->instance_epoch)) {
        /* Processing Order step 8: "`STALE_INSTANCE` when `instance_epoch` is
         * 0 or does not match the current instance", answered at the first
         * check that fails — so it outranks the capability, state and inhibit
         * refusals below it, but not step 6's refusal of an unrecognised
         * operation (`needed == 0`, kept above), and not the probe's, which
         * step 6 rejects as operation `NONE` before step 8 can reach it: a
         * Client that knows no epoch probes with 0 and must still be told the
         * current one, or nothing bootstraps. The refusal executes nothing —
         * no Unit, no state change, no window — and the status still answers
         * its own request whatever epoch it names (§ Instance Changes),
         * echoing it in requested_instance_epoch beside the current one.
         *
         * A generic stop is the step-8 exception § Stops names: "Acts on the
         * current instance whatever `instance_epoch` it carries", and "A stop
         * that carries epoch 0 acts on the current instance". So an
         * arm-delayed or epoch-lost Client's recovery DISARM runs rather than
         * being refused: the whole point of the exception is that a requester
         * who cannot learn the current instance can still make the Function
         * safe. This manager remembers no retired epochs across an
         * instance-only restart, so the exception's one refusal — a payload
         * the manager knows was replaced since the epoch the stop names —
         * never fires here, which is the documented behaviour for a manager
         * that "treats a stop that names an epoch it has not issued since the
         * restart as naming a replaced payload" only when it does not keep
         * the Function on the same equipment; this bench row does. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_STALE_INSTANCE;
    } else if (request_is_expired(req.request_time_usec, req.time_basis,
                                  req.valid_for_msec, now_usec,
                                  is_generic_stop(req.operation, fn) ||
                                      p.is_stop)) {
        /* Processing Order step 9: an unfresh request is refused before it can
         * run, answered at the first check that fails — so it outranks the
         * capability refusal below it, but not steps 6 to 8, which it sits
         * behind. The refusal executes nothing — no state change, no Unit, no
         * window — and the record claimed above holds it, so a repeat answers
         * from the record rather than being re-checked. The stop exception is
         * the helper's: a recovery DISARM stamped 0 on an `UNKNOWN` basis is
         * ageless, not expired. § Stops gives that same exception to a profile
         * stop — a disarm/deactivate-effect action under the current
         * descriptor — and p.is_stop carries it. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_EXPIRED;
    } else if (p.mismatch) {
        /* Processing Order step 10, made real by issue #36: a PROFILE
         * request names the description its meaning comes from, and this
         * manager's current descriptor is one number — pm->descriptor_revision,
         * the value PAYLOAD_INFO reports. Zero or another revision is
         * PROFILE_MISMATCH before any side effect; the profile_version of
         * the profile that declares the requested action or property is
         * compared in the same breath (classify computed both halves).
         * A generic request's descriptor_revision stays unchecked here —
         * that half is still #3's decision — #48's gate is step 6's
         * structure fields alone — and the generic suites prove this change
         * left them alone. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH;
    } else if (!p.is_profile &&
               (needed == 0 || (fn->capability_flags & needed) == 0)) {
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNSUPPORTED;
    } else if (p.unresolved) {
        /* Processing Order step 11 for PROFILE: no bound profile declares
         * the action or property, the matched declaration does not carry the
         * requested binding_id, the binding's role does not match the
         * request, or the property does not declare the role written. Not
         * the blanket UNSUPPORTED this answer was before issue #36. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION;
    } else if (p.bad_input) {
        /* Processing Order step 12: the input is not the RFC 8785
         * serialisation of a value that conforms — an action that declares
         * no inputSchema carried one, or the write's integer is malformed,
         * out of range, or not canonical. No side effect: the property keeps
         * its old value, which the next read shows. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INVALID_INPUT;
    } else if (p.action &&
               capability_for_operation(p.effect) != 0 &&
               (fn->capability_flags & capability_for_operation(p.effect)) == 0) {
        /* An action is reported exactly as the generic operation its
         * lifecycleEffect names would be — and that includes UNSUPPORTED:
         * an action that arms a Function with no arming to give answers as
         * a generic ARM would, whatever profile declared the action. The
         * three bound Functions advertise every effect their profiles use,
         * so no shipped row takes this branch. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNSUPPORTED;
    } else if (p.read) {
        /* A property read observes and changes nothing: no run holds it
         * ("A property read changes nothing, so it never makes the function
         * busy") and no control gate does. Its escape from the fault gate is
         * the manager's prevents-list stance — step 13 refuses an inhibition
         * only when the catalogue entry lists the operation in `prevents`,
         * and none is published (ADR-0005, §10) — not an exemption the law
         * gives a read. The value goes back as the RFC 8785
         * serialisation the manager itself writes; one that cannot fit the
         * 64-byte field is reported OUTPUT_TOO_LARGE with no output defined,
         * the completion the schema validated already stated. */
        if (p.entry->item == PM_PROFILE_ITEM_STR_READ) {
            const uint8_t len = canonical_json_str(p.entry->string_value,
                                                   rec.output);
            if (len == 0) {
                stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
                result = PAYLOAD_OPERATION_RESULT_OUTPUT_TOO_LARGE;
            } else {
                rec.output_len = len;
                stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
                result = PAYLOAD_OPERATION_RESULT_SUCCESS;
            }
        } else {
            rec.output_len = canonical_json_int(st->profile_value, rec.output);
            stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
            result = PAYLOAD_OPERATION_RESULT_SUCCESS;
        }
    } else if (p.write || (p.action && p.effect == 0)) {
        /* A property write, or an action whose lifecycleEffect is none: no
         * lifecycle precondition comes from this protocol, but the function
         * is busy for it while an operation is outstanding — § Lifecycle
         * Preconditions counts every request other than a stop or a property
         * read busy — so the write lands between runs, not across one. It
         * sits above the fault gate too — the same prevents-list stance the
         * read answers by, the law exempting reads from control and busy
         * rather than from step-13 inhibition, and nothing published making
         * a fault hold a write back. */
        if (find_running_activation(pm, req.function_id) >= 0) {
            stage = PAYLOAD_OPERATION_STAGE_REJECTED;
            result = PAYLOAD_OPERATION_RESULT_UNAVAILABLE;
        } else {
            if (p.write) {
                st->profile_value = p.write_value;
            }
            stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
            result = PAYLOAD_OPERATION_RESULT_SUCCESS;
        }
#if PGM_BENCH
    } else if (pm->inhibits[PM_INHIBIT_FAULT].active) {
        /* The payload's own fault refuses operations — a Fail-safe most of
         * all, since nothing short of a restart commands it back into action.
         * The refusal names the inhibited result rather than a bare
         * unavailability, and the fault's record goes out beside the answer so
         * the Client can see what is holding; the operation changes nothing. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INHIBITED;
        report_inhibit = true;
#endif
    } else if (eff_op == PAYLOAD_OPERATION_ARM && pm_inhibit_holds(pm)) {
        /* Arming before the window closes is refused, and the refusal names
         * an inhibited result rather than a bare unavailability; the
         * co-issued records beside the status say which one is holding. A
         * profile action whose effect is arm asks for the same arming and
         * meets the same hold. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INHIBITED;
        report_inhibit = true;
    } else if (eff_op == PAYLOAD_OPERATION_ACTIVATE && !p.is_profile &&
               fn->activation_pattern == PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS &&
               st->activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE) {
        /* Already running: § Lifecycle Preconditions — "A generic `ACTIVATE` of
         * a continuous function while `ACTIVE` completes with `SUCCESS` and
         * changes nothing", because the answers in that column "apply before
         * the precondition is checked, so a repeat of a state already reached
         * completes with SUCCESS rather than WRONG_STATE". No second run
         * begins: nothing is opened, no state report rides with the answer, and
         * the ACTIVE interval the first start began carries on untouched. An
         * action that activates does not get that answer: § Lifecycle
         * Preconditions gives it WRONG_STATE "for the same reason" the arming
         * action gets it — its input would not be applied — so it is not
         * exempted here and falls through to the precondition refusal. */
        stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
        result = PAYLOAD_OPERATION_RESULT_SUCCESS;
    } else if (eff_op == PAYLOAD_OPERATION_ACTIVATE &&
               (!activate_precondition_met(fn, st->activation_state) ||
                pool_dry)) {
        /* Not armed is not activatable, which covers the completed, spent
         * Function too, and an armed Function with nothing left to spend is
         * refused the same way. Where the pool is spent the co-issued pool
         * report names the exhausted condition beside the wrong-state
         * result. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_WRONG_STATE;
        report_pool = pool_dry;
    } else if (eff_op == PAYLOAD_OPERATION_ACTIVATE) {
        /* The run starts: the units are spent now, the Function moves onto
         * ACTIVATING, and the request stays open until the run ends on a
         * later tick or a stop preempts it first. A full-auto Mode
         * spends a burst from the one shared pool in this single Activation;
         * against a partly-filled magazine it spends what is left rather than
         * refusing or overspending, so the count lands at zero and the run
         * completes the magazine.
         *
         * The interval: a Function's `activation_duration_usec` is scaled by
         * the same bench factor that compresses the Safe separation timer, so
         * a capture runs at full speed or compressed and every Payload row
         * sets its own timing. A zero duration collapses the interval to the
         * grant instant and preserves today's next-tick behaviour for rows
         * that want it.
         *
         * The stage sequence with a non-zero interval becomes the documented
         * one — § Operations, activation-pattern table: "COMPLETED with
         * SUCCESS when the action finishes", reached through ACCEPTED at the
         * grant and EXECUTING while the run holds. ACCEPTED is permitted
         * latitude, not a mandate (the spec's "Latitude is recorded" note:
         * "`ACCEPTED` is never mandated, only shown"); we emit it because the
         * sequence diagrams show it. Dialect
         * (PAYLOAD_OPERATION_STAGE): "RECEIVED, ACCEPTED, EXECUTING, and
         * CANCELLING carry UNKNOWN". */
        if (function_advertises_resource(fn)) {
            uint32_t burst = fn->burst_size != 0 ? fn->burst_size : 1;
            uint32_t spend = burst < pm->pool.remaining_count ? burst
                                                              : pm->pool.remaining_count;
            pm->pool.remaining_count -= spend;
        }
        st->activation_state = PAYLOAD_ACTIVATION_STATE_ACTIVATING;
        st->activating_since_usec = now_usec;
        /* A new run starts with no cancellation of its own: the fields the
         * last run left behind must not answer a cancel of this one or close
         * it before its time. */
        st->cancel_pending = false;
        st->cancel_bound_answered = false;
        st->cancel_cancelling_reported = false;
        uint64_t run_usec = pm_scaled_duration_usec(pm->cfg,
                                                    fn->activation_duration_usec);
        st->activating_until_usec = now_usec + run_usec;
        stage = run_usec > 0 ? PAYLOAD_OPERATION_STAGE_ACCEPTED
                             : PAYLOAD_OPERATION_STAGE_EXECUTING;
        result = PAYLOAD_OPERATION_RESULT_UNKNOWN;
        report_state = true;
        report_pool = function_advertises_resource(fn);
        /* The separation opens the Safe separation window: arming is not
         * yet permitted until it closes, and the record says so. */
        window_opened = open_safe_separation(pm, now_usec);
    } else if ((eff_op == PAYLOAD_OPERATION_DISARM ||
                eff_op == PAYLOAD_OPERATION_DEACTIVATE) &&
               st->activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE) {
        /* The stop of a running CONTINUOUS Function — generic, or a profile
         * action whose effect deactivates: it "is reported exactly as the
         * generic ... DEACTIVATE operation would be". § Stops answers a
         * deactivate on arrival only from `DISARMED`, `ARMED`, `INACTIVE` or
         * `COMPLETED` — never from `ACTIVE` — and "an accepted stop that has not
         * already completed is always attempted on the device", so the request
         * is answered EXECUTING and completes on the device's answer that the
         * operation stopped, which pm_advance_activations observes on the first
         * tick strictly later than the row's stop interval. § Operations'
         * CONTINUOUS row and § Stops give where it lands: "`ARMED` if the
         * function stays armed, or otherwise `INACTIVE`" — and a disarm stops
         * it and takes the arming with it, so it lands DISARMED. */
        uint64_t stop_usec =
            pm_scaled_duration_usec(pm->cfg, fn->stop_duration_usec);
        st->stop_final_state =
            eff_op == PAYLOAD_OPERATION_DISARM
                ? PAYLOAD_ACTIVATION_STATE_DISARMED
                : (function_can_be_armed(fn) ? PAYLOAD_ACTIVATION_STATE_ARMED
                                             : PAYLOAD_ACTIVATION_STATE_INACTIVE);
        if (stop_usec != 0) {
            st->stop_pending = true;
            st->stop_due_usec = now_usec + stop_usec;
            st->activation_state = PAYLOAD_ACTIVATION_STATE_DEACTIVATING;
            stage = PAYLOAD_OPERATION_STAGE_EXECUTING;
            result = PAYLOAD_OPERATION_RESULT_UNKNOWN;
        } else {
            /* A row that says the device stops as the request is processed
             * completes at receipt: the state the stop asks for is reached
             * with the answer, which is the reading § Stops gives a stop whose
             * state is already reached. */
            st->activation_state = st->stop_final_state;
            stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
            result = PAYLOAD_OPERATION_RESULT_SUCCESS;
        }
        report_state = true;
    } else if ((eff_op == PAYLOAD_OPERATION_DISARM ||
                eff_op == PAYLOAD_OPERATION_DEACTIVATE) &&
               st->activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING) {
        /* A stop arriving while the Function is activating ends that
         * operation as preempted, on the activation's own status key: the
         * cause is named (a request) and, over the link, the stop's sender
         * is identified. Deactivate leaves the Function armed, disarm takes
         * it to disarmed. The unit the run spent stays spent — a stop is not
         * a Replenishment. */
        int8_t run = find_running_activation(pm, req.function_id);
        if (run >= 0) {
            struct pm_operation_record *running = &pm->operation_records[run];
            /* The stop ends the run whatever a cancel was waiting on, and it
             * ends it PREEMPTED rather than CANCELLED: § Stops, "A stop ends
             * every outstanding operation it conflicts with, whether or not
             * that operation is declared cancellable and whoever sent the
             * stop. The operation ends with stage CANCELLED and result
             * PREEMPTED, reported to its own requester." */
            st->cancel_pending = false;
            running->stage = PAYLOAD_OPERATION_STAGE_CANCELLED;
            running->result = PAYLOAD_OPERATION_RESULT_PREEMPTED;
            running->result_time_usec = now_usec;
            running->preempting_change_source = PAYLOAD_CHANGE_SOURCE_REQUEST;
            running->preempting_system_id = req.requester_system_id;
            running->preempting_component_id = req.requester_component_id;
            emit_operation_status(pm, running,
                                  running->target_system_id,
                                  running->target_component_id,
                                  now_usec, 0,
                                  PAYLOAD_OPERATION_STAGE_CANCELLED,
                                  PAYLOAD_OPERATION_RESULT_PREEMPTED, out);
        }
        st->activation_state = eff_op == PAYLOAD_OPERATION_DISARM
                                   ? PAYLOAD_ACTIVATION_STATE_DISARMED
                                   : PAYLOAD_ACTIVATION_STATE_ARMED;
        stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
        result = PAYLOAD_OPERATION_RESULT_SUCCESS;
        report_state = true;
    } else if (p.action && eff_op == PAYLOAD_OPERATION_ARM &&
               st->activation_state != PAYLOAD_ACTIVATION_STATE_DISARMED) {
        /* § Lifecycle Preconditions: a generic ARM while ARMED completes with
         * SUCCESS and changes nothing, but "an action that arms gets
         * WRONG_STATE, since its input would not be applied" — the repeat of
         * a state already reached is a generic operation's answer, not an
         * action's. The action asks for its arming only from DISARMED. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_WRONG_STATE;
    } else {
        /* Accepted. Arming moves the addressed Function on its own ladder and
         * nothing fans out; an already-satisfied request changes no state.
         * Completed yields only to Replenishment, so a stop or an arm against
         * a completed, spent Function succeeds where it stands and neither
         * reverses the activation that completed. */
        if (eff_op == PAYLOAD_OPERATION_ARM &&
            st->activation_state != PAYLOAD_ACTIVATION_STATE_ARMED &&
            st->activation_state != PAYLOAD_ACTIVATION_STATE_COMPLETED) {
            st->activation_state = PAYLOAD_ACTIVATION_STATE_ARMED;
            report_state = true;
        } else if (eff_op == PAYLOAD_OPERATION_DISARM &&
                   st->activation_state != PAYLOAD_ACTIVATION_STATE_DISARMED &&
                   st->activation_state != PAYLOAD_ACTIVATION_STATE_COMPLETED) {
            st->activation_state = PAYLOAD_ACTIVATION_STATE_DISARMED;
            report_state = true;
        }
        stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
        result = PAYLOAD_OPERATION_RESULT_SUCCESS;
    }
    rec.stage = stage;
    rec.result = result;
    /* The status is produced now, so the record ages a replay from this time. */
    rec.result_time_usec = now_usec;

    emit_operation_status(pm, &rec, msg->sysid, msg->compid, now_usec, 0,
                          stage, result, out);
    if (report_state) {
        /* This request is the cause of the state the report below first
         * observes: REQUEST with this request's own requester ids, so one
         * Client's arming and another Client's Activation read differently on
         * the wire, and a request that changed nothing notes no cause at all
         * (§ Operations, PAYLOAD_CHANGE_SOURCE_REQUEST). */
        pm_note_change(pm, (uint8_t)fn_index, PAYLOAD_CHANGE_SOURCE_REQUEST,
                       req.requester_system_id, req.requester_component_id,
                       now_usec);
        emit_payload_state(pm, (uint8_t)fn_index, now_usec, out);
        renewal_on_change(pm, (uint8_t)fn_index, now_usec);
    }
    if (report_pool) {
        emit_payload_resource(pm, (uint8_t)fn_index, now_usec, out);
    }
    if (window_opened) {
        emit_inhibit_reports(pm, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, now_usec, out);
    }
    if (report_inhibit) {
        /* The refusal names what is holding: every record still active goes
         * out beside the status, in table order. */
        for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
            if (pm->inhibits[i].active) {
                emit_inhibit_reports_filtered(pm,
                                              pm_inhibit_descriptors[i].inhibit_id,
                                              req.function_id, now_usec, out);
            }
        }
    }

    /* Update the record claimed early with the outcome actually reported. */
    pm->operation_records[record_slot] = rec;
}

/* Whether a recorded stage is final: the operation has an outcome and nothing
 * the device does afterwards can change it. § Cancellation step 3 rests the
 * whole cancel decision on this distinction: "A cancel whose target has
 * reached a final stage is answered exactly as a repeat of the target request
 * would be, with its recorded stage, result, and output." */
static bool stage_is_final(uint8_t stage)
{
    switch (stage) {
    case PAYLOAD_OPERATION_STAGE_COMPLETED:
    case PAYLOAD_OPERATION_STAGE_FAILED:
    case PAYLOAD_OPERATION_STAGE_REJECTED:
    case PAYLOAD_OPERATION_STAGE_CANCELLED:
        return true;
    default:
        return false;
    }
}

/* The cancellation exchange's turn on one observation of the Function's run.
 * Returns true when the cancellation has taken effect and the run ended here,
 * so the caller moves the Function off ACTIVATING and reports the change.
 *
 * § Cancellation, in the manager's own words:
 *   "Otherwise the _Payload Manager_ answers CANCELLING, and later CANCELLED
 *    once the cancellation has taken effect."
 *   "For a cancellable operation, the _Payload Manager_ answers within the
 *    `cancelResponseMsec` that the action, or the `genericOperations` entry,
 *    declares, measured from its receipt of the cancel. When the device has
 *    not decided by then ... it answers the current stage with
 *    `CANCEL_REFUSED` at that bound. A later decision still takes effect and
 *    is reported with `CANCELLING` or `CANCELLED`."
 *
 * So the answer is due at the earlier of the device's decision and the bound,
 * and the refusal rides the target's current, non-final stage: the dialect
 * admits DENIED, EXPIRED, UNSUPPORTED and CANCEL_REFUSED only "in a status
 * answering a PAYLOAD_OPERATION_CANCEL", on the stages that otherwise carry
 * UNKNOWN, and CANCELLED carries only CANCELLED or PREEMPTED.
 *
 * The device's answer arrives as two observations of the run, exactly as the
 * *Cancel Not Decided in Time* diagram draws them (the controller's "stopping"
 * and its "stopped"): CANCELLING at or after the decision instant, the close
 * on the first observation strictly later than it — the same discipline the
 * Activation interval and the Safe separation window use, so the injected
 * clock alone decides which tick reports which half. */
static bool pm_cancel_duty(struct payload_manager *pm, uint8_t fn_index,
                           uint64_t now_usec, struct pm_emit *out)
{
    struct pm_function_state *st = &pm->functions[fn_index];
    if (!st->cancel_pending) {
        return false;
    }
    int8_t run = find_running_activation(pm, pm->cfg->functions[fn_index].function_id);
    if (run < 0) {
        /* The run is gone — some other ending got there first. Nothing is
         * left to cancel, and a cancel already on its way is answered by the
         * record of whatever the run became. */
        st->cancel_pending = false;
        return false;
    }
    struct pm_operation_record *rec = &pm->operation_records[run];

    if (now_usec >= st->cancel_decision_due_usec) {
        if (!st->cancel_cancelling_reported) {
            st->cancel_cancelling_reported = true;
            rec->stage = PAYLOAD_OPERATION_STAGE_CANCELLING;
            rec->result = PAYLOAD_OPERATION_RESULT_UNKNOWN;
            rec->result_time_usec = now_usec;
            emit_operation_status(pm, rec, st->cancel_target_system_id,
                                  st->cancel_target_component_id, now_usec,
                                  st->cancel_time_usec,
                                  PAYLOAD_OPERATION_STAGE_CANCELLING,
                                  PAYLOAD_OPERATION_RESULT_UNKNOWN, out);
        }
        if (now_usec > st->cancel_decision_due_usec) {
            st->cancel_pending = false;
            rec->stage = PAYLOAD_OPERATION_STAGE_CANCELLED;
            rec->result = PAYLOAD_OPERATION_RESULT_CANCELLED;
            rec->result_time_usec = now_usec;
            emit_operation_status(pm, rec, st->cancel_target_system_id,
                                  st->cancel_target_component_id, now_usec,
                                  st->cancel_time_usec,
                                  PAYLOAD_OPERATION_STAGE_CANCELLED,
                                  PAYLOAD_OPERATION_RESULT_CANCELLED, out);
            return true;
        }
        return false;
    }

    if (now_usec >= st->cancel_bound_due_usec && !st->cancel_bound_answered) {
        st->cancel_bound_answered = true;
        emit_operation_status(pm, rec, st->cancel_target_system_id,
                              st->cancel_target_component_id, now_usec,
                              st->cancel_time_usec, rec->stage,
                              PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED, out);
    }
    return false;
}

static void handle_operation_cancel(struct payload_manager *pm,
                                    const mavlink_message_t *msg, uint64_t now_usec,
                                    struct pm_emit *out)
{
    mavlink_payload_operation_cancel_t cancel;
    mavlink_msg_payload_operation_cancel_decode(msg, &cancel);

    if (cancel.target_system != 0 && cancel.target_system != pm->cfg->system_id) {
        return;
    }
    if (cancel.target_component != 0 &&
        cancel.target_component != pm->cfg->component_id) {
        return;
    }

    int8_t idx = find_operation_record(pm, cancel.requester_system_id,
                                       cancel.requester_component_id,
                                       cancel.session_id, cancel.request_id);
    if (idx < 0) {
        /* § Cancellation step 2: "A cancel for which the _Payload Manager_
         * holds no record of the target request, or no longer holds its
         * outcome, or whose `payload_id` or `function_id` differs from the
         * target's, also gets no status, since no status could be matched to
         * it." A cancel for a request that never existed is therefore answered
         * by the record rules and falls silent — it is not a success, and it
         * is not a FAILED either: § Cancellation limits the answers to
         * "CANCELLING, a final stage, or one of these refusals", and FAILED is
         * none of them. The COMMAND_ACK FAILED ticket 13 pins belongs to the
         * command path, where a command that names something absent has an
         * acknowledgement to carry it; a cancel has only a status keyed on the
         * target request, and here there is no target to key it on.
         *
         * This is where the record the request gets before any status leaves
         * its mark: a request that passed steps 1 to 3 is recorded whether or
         * not a status went out for it, so a cancel for a request whose answer
         * was lost on the link still finds its record and is answered. Only a
         * key that was never a request at all is silent. */
        return;
    }
    struct pm_operation_record *rec = &pm->operation_records[idx];
    if (rec->payload_id != cancel.payload_id || rec->function_id != cancel.function_id) {
        return;
    }

    /* Step 3: the target has an outcome already, so the cancel is answered
     * exactly as a repeat of the target would be — the recorded stage, result
     * and output — and it cancels nothing. The answer rides the target's own
     * key with the cancel's stamp echoed, and the target's request is not
     * re-run or re-checked. */
    if (stage_is_final(rec->stage)) {
        emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                              cancel.request_time_usec, rec->stage, rec->result, out);
        return;
    }

    /* Step 5: EXPIRED when the cancel is not fresh, "judged by its own
     * request_time_usec, time_basis, and valid_for_msec as step 9 judges a
     * request" (§ Cancellation) — the request rule unchanged, a cancel never
     * being a stop. The answer carries the target's current, non-final stage
     * and changes nothing, like every answer from steps 4 to 7. */
    if (request_is_expired(cancel.request_time_usec, cancel.time_basis,
                           cancel.valid_for_msec, now_usec, false)) {
        emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                              cancel.request_time_usec, rec->stage,
                              PAYLOAD_OPERATION_RESULT_EXPIRED, out);
        return;
    }

    int8_t fn_index = -1;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (pm->cfg->functions[i].function_id == rec->function_id) {
            fn_index = i;
            break;
        }
    }
    const struct pm_function_config *fn =
        fn_index >= 0 ? &pm->cfg->functions[fn_index] : NULL;

    /* Step 6: UNSUPPORTED when the target is a property request, a stop, or a
     * generic operation that is not declared cancellable (§ Cancellation step
     * 6). With no catalogue published (ADR-0005) the declaration is the
     * payload row: a Function with `cancel_response_usec` 0 declares no
     * cancellable generic operation. And "a stop is never cancellable,
     * whatever is declared" — a DISARM/DEACTIVATE the manager has accepted but
     * not yet finished (the FUNCTION is on DEACTIVATING, the stop's own request
     * EXECUTING) is a stop, so a cancel naming it answers UNSUPPORTED, not the
     * step-7 CANCEL_REFUSED the old code fell through to because the state was
     * not ACTIVATING. The answer carries the target's current, non-final stage
     * and changes nothing, "so refusing a cancellation cannot turn a running
     * request into a rejected one, and the operation continues".
     * No profile action on the shipped rows declares a `cancelResponseMsec`
     * (that declaration would be the action's own, in the catalogue), so a
     * cancel of a profile action in flight answers UNSUPPORTED like any
     * operation not declared cancellable. shortcut: when a row declares an
     * action's own bound, this check reads that declaration for a PROFILE
     * target instead of refusing all of them. */
    if (fn == NULL || fn->cancel_response_usec == 0 ||
        rec->operation == PAYLOAD_OPERATION_PROFILE ||
        is_generic_stop(rec->operation, fn)) {
        emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                              cancel.request_time_usec, rec->stage,
                              PAYLOAD_OPERATION_RESULT_UNSUPPORTED, out);
        return;
    }
    struct pm_function_state *st = &pm->functions[fn_index];
    if (st->activation_state != PAYLOAD_ACTIVATION_STATE_ACTIVATING) {
        emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                              cancel.request_time_usec, rec->stage,
                              PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED, out);
        return;
    }

    /* The target is a cancellable operation in flight: the manager asks the
     * device to stop it and owes an answer by its own receipt plus the
     * declared bound. A second cancel refreshes the stamp, the address and the
     * two deadlines — each cancel is timed "measured from its receipt of the
     * cancel" — but leaves the CANCELLING report alone, so a repeat never
     * reports the same stage twice, and answers at most once per cancel at the
     * bound. */
    st->cancel_pending = true;
    st->cancel_time_usec = cancel.request_time_usec;
    st->cancel_target_system_id = msg->sysid;
    st->cancel_target_component_id = msg->compid;
    st->cancel_requester_system_id = cancel.requester_system_id;
    st->cancel_requester_component_id = cancel.requester_component_id;
    st->cancel_bound_due_usec =
        now_usec + pm_scaled_duration_usec(pm->cfg, fn->cancel_response_usec);
    st->cancel_decision_due_usec =
        now_usec + pm_scaled_duration_usec(pm->cfg, fn->cancel_decision_usec);
    if (!st->cancel_cancelling_reported) {
        st->cancel_bound_answered = false;
    }

    /* A device that answers at once is decided before this call returns, and
     * the answer goes out with the cancel, not on a later tick. */
    pm_cancel_duty(pm, (uint8_t)fn_index, now_usec, out);
}

/* Where a run ending leaves the Function's ladder position, for the endings
 * that are not a CONTINUOUS interval close: COMPLETED when the pool it draws on
 * is spent, ARMED with units left. A cancellation and a fault both land here; a
 * CONTINUOUS interval close returns ACTIVE before reaching this and is not it. */
static uint8_t post_run_ladder_state(const struct payload_manager *pm,
                                     uint8_t fn_index)
{
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    return (function_advertises_resource(fn) && pm->pool.remaining_count == 0)
               ? PAYLOAD_ACTIVATION_STATE_COMPLETED
               : PAYLOAD_ACTIVATION_STATE_ARMED;
}

/* Close the Function's running activation record at the end of a run: stamp the
 * final stage and result on it and answer the recorded request under its own
 * key. Shared by the three endings that resolve their record in place — the
 * stop, the fault and the interval close — each passing the stage and result it
 * owes. A Function with no running activation record emits nothing. */
static void end_run_record(struct payload_manager *pm, uint8_t fn_index,
                           uint8_t stage, uint16_t result, uint64_t now_usec,
                           struct pm_emit *out)
{
    int8_t run = find_running_activation(pm, pm->cfg->functions[fn_index].function_id);
    if (run < 0) {
        return;
    }
    struct pm_operation_record *running = &pm->operation_records[run];
    running->stage = stage;
    running->result = result;
    running->result_time_usec = now_usec;
    emit_operation_status(pm, running, running->target_system_id,
                          running->target_component_id, now_usec, 0,
                          stage, result, out);
}

/* Where the end of the configured interval leaves a Function whose run was
 * closed by time, rather than by a stop or by a fault.
 *
 * For a CONTINUOUS Function the interval on the row is the time the device
 * takes to get operation STARTED, not the length of the run: § Operations'
 * CONTINUOUS row completes the start request "once operation has started" and
 * PAYLOAD_ACTIVATION_STATE says of ACTIVE that "for a continuous function this
 * state persists until deactivation or failure". So the end of the interval
 * completes the start with the Function ACTIVE and the run carries on until a
 * stop ends it — nothing here closes it by itself.
 *
 * Every other pattern's interval is the action itself, so its end returns the
 * Function to the state it rests in: COMPLETED when the pool it draws on is
 * spent, ARMED with units left. A run a stop or a fault ended never comes this
 * way: its operation never began, so those endings leave even a continuous
 * Function at its resting state. */
static uint8_t interval_close_activation_state(const struct payload_manager *pm,
                                              uint8_t fn_index)
{
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    if (fn->activation_pattern == PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS) {
        return PAYLOAD_ACTIVATION_STATE_ACTIVE;
    }
    return post_run_ladder_state(pm, fn_index);
}

/* End the Activation runs whose time is up, and any run a fault has landed
 * inside its interval, which ends as FAILED with FAULT rather than
 * completing. A run that spent the last unit of the shared pool leaves its
 * Function completed; one with units left returns to armed, ready for the
 * next discrete activation; a CONTINUOUS Function's interval ends the start,
 * so its run closes at ACTIVE and keeps running. Each ending answers its
 * recorded request under the key it was opened with and reports the Function's
 * new ladder position. */
static uint8_t pm_advance_activations(struct payload_manager *pm, uint64_t now_usec,
                                      struct pm_emit *out)
{
    uint8_t reported_mask = 0;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        struct pm_function_state *st = &pm->functions[i];
        /* A stop of a running CONTINUOUS Function is the other thing this loop
         * waits on: the Function is on DEACTIVATING rather than ACTIVATING
         * while the device puts it out, so the visit happens before the
         * ACTIVATING test below. The device's answer is the first tick
         * strictly later than the row's stop interval — the same discipline the
         * start interval, the Safe separation window and the cancellation all
         * use, so the injected clock alone decides which tick reports which
         * half — and it completes the stop's own request and reports where the
         * stop left the Function. */
        if (st->stop_pending) {
            if (now_usec <= st->stop_due_usec) {
                continue; /* still stopping: the device has not answered */
            }
            st->stop_pending = false;
            st->activation_state = st->stop_final_state;
            end_run_record(pm, i, PAYLOAD_OPERATION_STAGE_COMPLETED,
                           PAYLOAD_OPERATION_RESULT_SUCCESS, now_usec, out);
            /* The cause is the one the stop request was noted with when it was
             * accepted: a change made in carrying out an accepted request keeps
             * that request as its source, including the report that ends it, so
             * no re-note happens here. */
            emit_payload_state(pm, i, now_usec, out);
            renewal_on_change(pm, i, now_usec);
            reported_mask |= (uint8_t)(1u << i);
            continue;
        }
        if (st->activation_state != PAYLOAD_ACTIVATION_STATE_ACTIVATING) {
            continue;
        }
        /* A cancel the manager accepted is answered before the run's own
         * timing is considered: the device has been told to stop, so the
         * decision it returns owns the ending. When it has taken effect the
         * run ends CANCELLED here and never reaches COMPLETED, whatever the
         * interval still had left; the Unit it spent at the grant stays spent,
         * because a cancellation is not a Replenishment. The Function leaves
         * ACTIVATING on the ladder the way every other ending of a run does —
         * COMPLETED on a spent pool, ARMED with units left — and the change
         * the report below names is the cancel: a REQUEST with the cancel's
         * own requester pair, § Operations' PAYLOAD_CHANGE_SOURCE_REQUEST
         * ("The change requester fields identify its original requester"). */
        if (pm_cancel_duty(pm, i, now_usec, out)) {
            st->activation_state = post_run_ladder_state(pm, i);
            pm_note_change(pm, i, PAYLOAD_CHANGE_SOURCE_REQUEST,
                           st->cancel_requester_system_id,
                           st->cancel_requester_component_id, now_usec);
            emit_payload_state(pm, i, now_usec, out);
            renewal_on_change(pm, i, now_usec);
            reported_mask |= (uint8_t)(1u << i);
            continue;
        }
#if PGM_BENCH
        /* A fault landing inside the interval ends the run as a failure
         * instead of letting it finish: § Operations — "One that a fault
         * ends reports FAILED with FAULT." FAILED carries FAULT is a pair
         * the dialect declares valid (military.h PAYLOAD_OPERATION_STAGE);
         * any other pairing would be discarded by a receiver as an unknown
         * outcome. The run never reaches COMPLETED and the Unit spent at
         * the grant stays spent: the failure takes the same post-run ladder
         * position the success does (COMPLETED on a spent pool, ARMED with
         * units left), and only a Replenishment returns the Unit.
         *
         * The cause the following state report names is the fault itself,
         * not the request that opened the run: this is the one ending of an
         * accepted run that re-notes through pm_note_change —
         * PAYLOAD_CHANGE_SOURCE_FUNCTION, which the dialect gives for a
         * change the Function made by itself "after a fault", requester
         * pair 0. A fault that lands between runs never reaches this
         * branch: the Function is off ACTIVATING and the completed record
         * is no longer a running activation, so no failure is fabricated
         * for a request that already completed. */
        if (pm_fault_active(&pm->fault_state)) {
            /* The run ends by the fault, so whatever cancel was waiting on the
             * device has nothing left to stop: the record is final and a later
             * copy of the cancel answers from it. */
            st->cancel_pending = false;
            st->activation_state = post_run_ladder_state(pm, i);
            end_run_record(pm, i, PAYLOAD_OPERATION_STAGE_FAILED,
                           PAYLOAD_OPERATION_RESULT_FAULT, now_usec, out);
            pm_note_change(pm, i, PAYLOAD_CHANGE_SOURCE_FUNCTION, 0, 0, now_usec);
            emit_payload_state(pm, i, now_usec, out);
            renewal_on_change(pm, i, now_usec);
            reported_mask |= (uint8_t)(1u << i);
            continue;
        }
#endif
        /* End of the configured interval, or the grant instant for a
         * zero-duration row (activating_until_usec was set to the grant
         * there), so the close is on the first tick strictly later than
         * that instant. Same discipline the Safe separation window uses. */
        uint64_t until = st->activating_until_usec != 0 ? st->activating_until_usec
                                                          : st->activating_since_usec;
        if (now_usec <= until) {
            /* Still inside the interval: on the first tick strictly later
             * than the grant, an ACCEPTED grant moves to EXECUTING under the
             * same status key, so a Client sees "granted, running, finished"
             * as three moments on the wire. The Function's ladder position
             * is unchanged (ACTIVATING throughout), so no state report rides
             * with it.
             *
             * A zero-duration row has no ACCEPTED to move on (the grant
             * already answered EXECUTING), so nothing is emitted here and
             * today's next-tick behaviour is preserved exactly.
             *
             * Dialect (PAYLOAD_OPERATION_STAGE): EXECUTING carries UNKNOWN. */
            if (now_usec > st->activating_since_usec) {
                int8_t run = find_running_activation(pm,
                                                     pm->cfg->functions[i].function_id);
                if (run >= 0 &&
                    pm->operation_records[run].stage == PAYLOAD_OPERATION_STAGE_ACCEPTED) {
                    struct pm_operation_record *running = &pm->operation_records[run];
                    running->stage = PAYLOAD_OPERATION_STAGE_EXECUTING;
                    emit_operation_status(pm, running,
                                          running->target_system_id,
                                          running->target_component_id,
                                          now_usec, 0,
                                          PAYLOAD_OPERATION_STAGE_EXECUTING,
                                          PAYLOAD_OPERATION_RESULT_UNKNOWN, out);
                }
            }
            continue;
        }
        /* The run's own interval ended with the device still undecided on a
         * cancel: the operation ran to its actual outcome, which is what
         * § Cancellation says it does when no decision arrived first ("the
         * operation continues, unless a later decision after a refusal at the
         * bound cancels it"), so it COMPLETES and the waiting cancel is
         * dropped — a later copy of it is answered from this record by step 3.
         * The Unit it spent stays spent: a completion is not a Replenishment. */
        st->cancel_pending = false;
        st->activation_state = interval_close_activation_state(pm, i);
        end_run_record(pm, i, PAYLOAD_OPERATION_STAGE_COMPLETED,
                       PAYLOAD_OPERATION_RESULT_SUCCESS, now_usec, out);
        /* A completion is an observable occurrence, and on the Function
         * whose profile binds events it is a bound one: the EVENT rides
         * this tick out on the change-driven reserve (issue #33). The
         * CONTINUOUS close of the start interval is not a completion —
         * that run carries on until a stop ends it — and a Function with
         * no bound profile, like the bomb's proximity, sends nothing. */
        if (pm->cfg->functions[i].activation_pattern !=
            PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS) {
            emit_bound_event(pm, i, PM_EVENT_SUB_ACTIVATION_COMPLETED,
                             PM_EVENT_LOGS_INFO, now_usec, out);
        }
        /* The run ending is a state change: its report is the change-driven
         * one and re-anchors the renewal duty, which then carries the new
         * state — on indefinitely if the ending left it live, for the
         * three-period tail if it left the live condition (COMPLETED).
         * The cause is the one noted when the run was granted: a change made
         * in carrying out an accepted request keeps that request as its
         * source, including the state that ends the run (§ Operations,
         * PAYLOAD_CHANGE_SOURCE), so no re-note happens here, and a run a
         * Function started for itself ends under the FUNCTION cause it was
         * noted with instead. */
        emit_payload_state(pm, i, now_usec, out);
        renewal_on_change(pm, i, now_usec);
        reported_mask |= (uint8_t)(1u << i);
    }
    return reported_mask;
}


/* Answer a client's TIMESYNC request (tc1 == 0) from the same monotonic
 * clock the reports stamp, converted to the nanoseconds TIMESYNC carries, so
 * a client can age reports without a real-time clock. A TIMESYNC with tc1
 * already filled is the client's echo of our answer, not a request. */
static void handle_timesync(const struct payload_manager *pm,
                            const mavlink_message_t *msg, uint64_t now_usec,
                            struct pm_emit *out)
{
    mavlink_timesync_t ts;
    mavlink_msg_timesync_decode(msg, &ts);

    if (ts.tc1 != 0 || out->count == PM_MAX_EMIT) {
        return;
    }
    /* The answer follows common.xml: tc1 is the responding component's
     * timestamp, ts1 mirrors back the requester's. */
    mavlink_msg_timesync_pack(pm->cfg->system_id, pm->cfg->component_id,
                              &out->msgs[out->count++],
                              (int64_t)(now_usec * 1000ULL), ts.ts1,
                              (uint8_t)msg->sysid, (uint8_t)msg->compid);
}

/* ---- Read-only File Transfer for the served documents (issue #35) ----
 *
 * MAVLink FTP v1 (https://mavlink.io/en/services/ftp.html): every request
 * arrives inside a FILE_TRANSFER_PROTOCOL frame whose 251-byte payload
 * opens with the FTP header — seq, session, opcode, size, req_opcode,
 * burst_complete, padding, offset — followed by data. This server answers
 * the read side over the two served documents: open, read, burst-read,
 * CRC32, terminate. The write and directory opcodes answer NAK
 * UnknownCommand.
 * shortcut: one open read session, no directory, and a served-file table
 * fixed to the three generated documents; upgrade when a writer shows up or
 * the inventory outgrows the table. */
#define PM_FTP_HDR_LEN 12
#define PM_FTP_DATA_MAX \
    (MAVLINK_MSG_FILE_TRANSFER_PROTOCOL_FIELD_PAYLOAD_LEN - PM_FTP_HDR_LEN)
#define PM_FTP_FILE_METADATA  0
#define PM_FTP_FILE_CATALOGUE 1
#define PM_FTP_FILE_EVENTS    2

static void ftp_file(const struct payload_manager *pm, uint8_t idx,
                     const uint8_t **bytes, uint16_t *len, uint32_t *crc)
{
    if (idx == PM_FTP_FILE_METADATA) {
        *bytes = pm->metadata_bytes;
        *len = pm->metadata_len;
        *crc = pm->metadata_crc32;
    } else if (idx == PM_FTP_FILE_EVENTS) {
        *bytes = pm->events_bytes;
        *len = pm->events_len;
        *crc = pm->events_crc32;
    } else {
        *bytes = pm->catalogue_bytes;
        *len = pm->catalogue_len;
        *crc = pm->catalogue_crc32;
    }
}

/* Which served file a requested path names, or -1: the match is on the
 * last path segment, so any directory or @-alias prefix a Client carries
 * still finds the document. */
static int ftp_served_file(const uint8_t *data, uint8_t size)
{
    char path[PM_FTP_DATA_MAX + 1];
    memcpy(path, data, size);
    path[size] = '\0';
    const char *slash = strrchr(path, '/');
    const char *name = (slash != NULL) ? slash + 1 : path;
    if (strcmp(name, PM_METADATA_NAME) == 0) {
        return PM_FTP_FILE_METADATA;
    }
    if (strcmp(name, PM_CATALOGUE_NAME) == 0) {
        return PM_FTP_FILE_CATALOGUE;
    }
    if (strcmp(name, PM_EVENTS_NAME) == 0) {
        return PM_FTP_FILE_EVENTS;
    }
    return -1;
}

static void emit_ftp_reply(const struct payload_manager *pm,
                           const mavlink_message_t *req, uint16_t seq,
                           uint8_t session, uint8_t opcode, uint8_t req_opcode,
                           uint8_t burst_complete, uint32_t offset,
                           const uint8_t *data, uint8_t size,
                           struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    uint8_t payload[MAVLINK_MSG_FILE_TRANSFER_PROTOCOL_FIELD_PAYLOAD_LEN];
    memset(payload, 0, sizeof(payload));
    payload[0] = (uint8_t)(seq & 0xff);
    payload[1] = (uint8_t)(seq >> 8);
    payload[2] = session;
    payload[3] = opcode;
    payload[4] = size;
    payload[5] = req_opcode;
    payload[6] = burst_complete;
    payload[8] = (uint8_t)(offset & 0xff);
    payload[9] = (uint8_t)((offset >> 8) & 0xff);
    payload[10] = (uint8_t)((offset >> 16) & 0xff);
    payload[11] = (uint8_t)((offset >> 24) & 0xff);
    if (size > 0) {
        memcpy(payload + PM_FTP_HDR_LEN, data, size);
    }
    /* The FTP frame carries no source component id, so the reply goes back
     * to the request's packet source. */
    mavlink_msg_file_transfer_protocol_pack(pm->cfg->system_id,
                                            pm->cfg->component_id,
                                            &out->msgs[out->count++], 0,
                                            req->sysid, req->compid, payload);
}

static void ftp_ack(const struct payload_manager *pm,
                    const mavlink_message_t *req, uint16_t seq, uint8_t session,
                    uint8_t req_opcode, uint32_t offset, const uint8_t *data,
                    uint8_t size, struct pm_emit *out)
{
    emit_ftp_reply(pm, req, seq, session, MAV_FTP_OPCODE_ACK, req_opcode, 0,
                   offset, data, size, out);
}

static void ftp_nak(const struct payload_manager *pm,
                    const mavlink_message_t *req, uint16_t seq, uint8_t session,
                    uint8_t req_opcode, uint8_t err, struct pm_emit *out)
{
    emit_ftp_reply(pm, req, seq, session, MAV_FTP_OPCODE_NAK, req_opcode, 0, 0,
                   &err, 1, out);
}

static void handle_ftp(struct payload_manager *pm, const mavlink_message_t *msg,
                       struct pm_emit *out)
{
    mavlink_file_transfer_protocol_t ftp;
    mavlink_msg_file_transfer_protocol_decode(msg, &ftp);
    if (!command_for_this_manager(pm, ftp.target_system,
                                  ftp.target_component)) {
        return;
    }
    const uint8_t *p = ftp.payload;
    uint16_t seq = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
    uint8_t session = p[2];
    uint8_t opcode = p[3];
    uint8_t size = (p[4] > PM_FTP_DATA_MAX) ? PM_FTP_DATA_MAX : p[4];
    uint32_t offset = (uint32_t)p[8] | ((uint32_t)p[9] << 8) |
                      ((uint32_t)p[10] << 16) | ((uint32_t)p[11] << 24);
    const uint8_t *bytes;
    uint16_t len;
    uint32_t crc;
    uint8_t data4[4];
    int file;

    switch (opcode) {
    case MAV_FTP_OPCODE_NONE: /* ignored, always ACKed */
        ftp_ack(pm, msg, seq, session, opcode, 0, NULL, 0, out);
        break;
    case MAV_FTP_OPCODE_RESETSESSION:
        pm->ftp_session = 0;
        ftp_ack(pm, msg, seq, 0, opcode, 0, NULL, 0, out);
        break;
    case MAV_FTP_OPCODE_TERMINATESESSION:
        if (session == 0 || session != pm->ftp_session) {
            ftp_nak(pm, msg, seq, session, opcode,
                    MAV_FTP_ERR_INVALIDSESSION, out);
        } else {
            pm->ftp_session = 0;
            ftp_ack(pm, msg, seq, session, opcode, 0, NULL, 0, out);
        }
        break;
    case MAV_FTP_OPCODE_OPENFILERO:
        file = ftp_served_file(p + PM_FTP_HDR_LEN, size);
        if (file < 0) {
            ftp_nak(pm, msg, seq, 0, opcode, MAV_FTP_ERR_FILENOTFOUND, out);
            break;
        }
        /* One open read session: a new open replaces the old, and numbers
         * only repeat after 255 opens. */
        pm->ftp_next_session = (uint8_t)(pm->ftp_next_session + 1u);
        if (pm->ftp_next_session == 0) {
            pm->ftp_next_session = 1;
        }
        pm->ftp_session = pm->ftp_next_session;
        pm->ftp_session_file = (uint8_t)file;
        ftp_file(pm, (uint8_t)file, &bytes, &len, &crc);
        data4[0] = (uint8_t)(len & 0xff);
        data4[1] = (uint8_t)((len >> 8) & 0xff);
        data4[2] = (uint8_t)((len >> 16) & 0xff);
        data4[3] = (uint8_t)(len >> 24);
        ftp_ack(pm, msg, seq, pm->ftp_session, opcode, 0, data4, 4, out);
        break;
    case MAV_FTP_OPCODE_READFILE:
        if (session == 0 || session != pm->ftp_session) {
            ftp_nak(pm, msg, seq, session, opcode, MAV_FTP_ERR_INVALIDSESSION,
                    out);
            break;
        }
        ftp_file(pm, pm->ftp_session_file, &bytes, &len, &crc);
        if (offset >= len) {
            ftp_nak(pm, msg, seq, session, opcode, MAV_FTP_ERR_EOF, out);
            break;
        }
        {
            uint16_t n = (uint16_t)(len - offset);
            if (n > size) {
                n = size;
            }
            ftp_ack(pm, msg, seq, session, opcode, offset, bytes + offset,
                    (uint8_t)n, out);
        }
        break;
    case MAV_FTP_OPCODE_BURSTREADFILE:
        if (session == 0 || session != pm->ftp_session) {
            ftp_nak(pm, msg, seq, session, opcode, MAV_FTP_ERR_INVALIDSESSION,
                    out);
            break;
        }
        ftp_file(pm, pm->ftp_session_file, &bytes, &len, &crc);
        {
            uint32_t at = (offset < len) ? offset : len;
            uint32_t remaining = (uint32_t)(len - at);
            data4[0] = (uint8_t)(remaining & 0xff);
            data4[1] = (uint8_t)((remaining >> 8) & 0xff);
            data4[2] = (uint8_t)((remaining >> 16) & 0xff);
            data4[3] = (uint8_t)(remaining >> 24);
            ftp_ack(pm, msg, seq, session, opcode, offset, data4, 4, out);
            uint16_t chunk = (size != 0) ? size : PM_FTP_DATA_MAX;
            /* The whole burst must fit the one emit set it shares with the
             * frames around it, so a Client asking for a chunk smaller than
             * the file divided by that set gets the bigger chunk.
             * shortcut: bursts do not span ticks; upgrade when a Client
             * needs chunks below this floor. */
            uint16_t floor_chunk =
                (uint16_t)((remaining + (PM_MAX_EMIT - 2)) / (PM_MAX_EMIT - 2));
            if (chunk < floor_chunk) {
                chunk = floor_chunk;
            }
            for (;;) {
                uint16_t n = (uint16_t)((remaining > chunk) ? chunk : remaining);
                bool last = (n >= remaining);
                seq = (uint16_t)(seq + 1); /* burst data are new messages */
                emit_ftp_reply(pm, msg, seq, session, opcode, opcode,
                               last ? 1 : 0, at, bytes + at, (uint8_t)n, out);
                if (last) {
                    break;
                }
                at += n;
                remaining -= n;
            }
        }
        break;
    case MAV_FTP_OPCODE_CALCFILECRC:
        file = ftp_served_file(p + PM_FTP_HDR_LEN, size);
        if (file < 0) {
            ftp_nak(pm, msg, seq, 0, opcode, MAV_FTP_ERR_FILENOTFOUND, out);
            break;
        }
        ftp_file(pm, (uint8_t)file, &bytes, &len, &crc);
        data4[0] = (uint8_t)(crc & 0xff);
        data4[1] = (uint8_t)((crc >> 8) & 0xff);
        data4[2] = (uint8_t)((crc >> 16) & 0xff);
        data4[3] = (uint8_t)(crc >> 24);
        ftp_ack(pm, msg, seq, session, opcode, 0, data4, 4, out);
        break;
    default:
        ftp_nak(pm, msg, seq, session, opcode, MAV_FTP_ERR_UNKNOWNCOMMAND, out);
        break;
    }
}

/* The Events interface's retransmission exchange (issue #33): "Respond to
 * a REQUEST_EVENT by handling each sequence number from first_sequence to
 * last_sequence (the range may wrap): if the event is still in the buffer,
 * re-send it in an EVENT message; otherwise send a RESPONSE_EVENT_ERROR
 * addressed to the requester" with the requested sequence, reason
 * UNAVAILABLE, and sequence_oldest_available the oldest buffered sequence
 * number after the requested one. A buffer holding nothing answers with
 * the next sequence to be issued.
 * shortcut: the emit set bounds how many answers one request carries out;
 * a range beyond it is answered as far as it fits and the Client re-sends
 * its REQUEST_EVENT after its own timeout, upgrade when a Client asks for
 * more than PM_MAX_EMIT events at once. */
static void handle_request_event(struct payload_manager *pm,
                                 const mavlink_message_t *msg,
                                 struct pm_emit *out)
{
    mavlink_request_event_t rq;
    mavlink_msg_request_event_decode(msg, &rq);
    if ((rq.target_system != 0 && rq.target_system != pm->cfg->system_id) ||
        (rq.target_component != 0 &&
         rq.target_component != pm->cfg->component_id)) {
        return; /* someone else's events are not ours to re-send */
    }
    uint16_t oldest_available;
    if (pm->event_count == 0) {
        oldest_available = (uint16_t)(pm->event_sequence + 1u);
    } else {
        oldest_available = mavlink_msg_event_get_sequence(
            &pm->event_ring[(uint8_t)((pm->event_next + PM_EVENT_RING -
                                       pm->event_count) % PM_EVENT_RING)]);
    }
    uint16_t seq = rq.first_sequence;
    for (;;) {
        const mavlink_message_t *stored = NULL;
        for (uint8_t i = 0; i < pm->event_count; i++) {
            const mavlink_message_t *cand = &pm->event_ring[(uint8_t)(
                (pm->event_next + PM_EVENT_RING - 1u - i) % PM_EVENT_RING)];
            if (mavlink_msg_event_get_sequence(cand) == seq) {
                stored = cand;
                break;
            }
        }
        if (out->count == PM_MAX_EMIT) {
            break; /* the shortcut above: the rest is the Client's to re-ask */
        }
        if (stored != NULL) {
            out->msgs[out->count++] = *stored;
        } else {
            mavlink_msg_response_event_error_pack(
                pm->cfg->system_id, pm->cfg->component_id,
                &out->msgs[out->count++], msg->sysid, msg->compid, seq,
                oldest_available, MAV_EVENT_ERROR_REASON_UNAVAILABLE);
        }
        if (seq == rq.last_sequence) {
            break;
        }
        seq = (uint16_t)(seq + 1u); /* the requested range may wrap */
    }
}

/* The latest system-manager CONTROL_STATUS replaces the control state the
 * manager applies at step 5 (§ Operator Control): "It applies the protocol
 * ... once the system manager's CONTROL_STATUS, the one with
 * GCS_CONTROL_STATUS_FLAGS_SYSTEM_MANAGER set, arrives, and it keeps the
 * latest one until a newer one replaces it." A status from any other system,
 * or one that does not set that bit, is one GCS's own view of who is in
 * control and does not steer the manager, so it is ignored. The fields are
 * read straight from the payload because the message is outside this build's
 * generated dialect; a short frame is not trusted and is dropped.
 * shortcut: a frame with a msgid outside the generated dialect arrives at
 * this pass-through flagged BAD_CRC (the parser keeps no CRC-extra entry for
 * 512) and is taken unverified, and CONTROL_STATUS is the first such frame
 * steering an authorisation decision; upgrade by generating 512 into the
 * dialect. */
static void handle_control_status(struct payload_manager *pm,
                                  const mavlink_message_t *msg)
{
    if (msg->len < PM_CONTROL_STATUS_LEN) {
        return;
    }
    const uint8_t *payload = (const uint8_t *)_MAV_PAYLOAD(msg);
    if ((payload[0] & PM_CONTROL_STATUS_SYSTEM_MANAGER) == 0) {
        return;
    }
    pm->control_gcs_main = payload[1];
    memcpy(pm->control_gcs_secondary, &payload[2],
           sizeof(pm->control_gcs_secondary));
    pm->control_active = true;
}

void payload_manager_handle_message(struct payload_manager *pm,
                                    const mavlink_message_t *msg,
                                    uint64_t now_usec, struct pm_emit *out)
{
    out->count = 0;
    pm_refresh_signing_clock(pm, now_usec);
    pm_refresh_replenishment(pm, now_usec);

    /* The dialect drops an unsigned frame other than the signing setup
     * without an answer — but only while the signing switch is on. */
    if (!(msg->incompat_flags & MAVLINK_IFLAG_SIGNED) &&
        !payload_manager_accept_unsigned(pm, msg->msgid)) {
        return;
    }

    switch (msg->msgid) {
    case MAVLINK_MSG_ID_COMMAND_LONG:
        handle_command_long(pm, msg, now_usec, out);
        break;
    case MAVLINK_MSG_ID_COMMAND_INT:
        handle_command_int(pm, msg, out);
        break;
    case MAVLINK_MSG_ID_TIMESYNC:
        handle_timesync(pm, msg, now_usec, out);
        break;
    case MAVLINK_MSG_ID_PAYLOAD_OPERATION_REQUEST:
        handle_operation_request(pm, msg, now_usec, out);
        break;
    case MAVLINK_MSG_ID_PAYLOAD_OPERATION_CANCEL:
        handle_operation_cancel(pm, msg, now_usec, out);
        break;
    case MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL:
        handle_ftp(pm, msg, out);
        break;
    case MAVLINK_MSG_ID_REQUEST_EVENT:
        handle_request_event(pm, msg, out);
        break;
    case PM_MSG_ID_CONTROL_STATUS:
        handle_control_status(pm, msg);
        break;
    default:
        break;
    }
}
