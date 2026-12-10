/* Payload Manager configuration: the capability profile entries and the
 * three shipped payload tables (the bomb, the firearm and the dropper). */

#include "payload_manager_priv.h"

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

