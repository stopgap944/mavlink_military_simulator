#include "payload_manager.h"

#include <string.h>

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
                                PAYLOAD_CAPABILITY_FLAGS_RESOURCE,
            .valid_for_msec = 1000,
            .function_label = "command-detonate",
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
                                PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING,
            .valid_for_msec = 1000,
            .function_label = "proximity",
        },
    },
};

void payload_manager_init(struct payload_manager *pm, const struct pm_config *cfg)
{
    memset(pm, 0, sizeof(*pm));
    pm->cfg = cfg;
}

/* ---- Stubs for later tickets ----
 * Epochs: the epoch ticket persists the instance epoch and bumps the manager
 * epoch on restart; both stay at their first-instance value here.
 * Activation state: the arming ticket adds per-Function state on the ladder;
 * every Function boots DISARMED until then. */
#define PM_STUB_INSTANCE_EPOCH 1ULL
#define PM_STUB_MANAGER_EPOCH 1ULL

static uint32_t pm_mirror_activation_state(const struct payload_manager *pm)
{
    (void)pm;
    return PAYLOAD_ACTIVATION_STATE_DISARMED;
}

static void emit_heartbeat(const struct payload_manager *pm, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    mavlink_msg_heartbeat_pack(pm->cfg->system_id, pm->cfg->component_id,
                               &out->msgs[out->count++],
                               MAV_TYPE_GENERIC, MAV_AUTOPILOT_INVALID,
                               0, pm_mirror_activation_state(pm),
                               MAV_STATE_ACTIVE);
}

void payload_manager_tick(struct payload_manager *pm, uint64_t now_usec,
                          struct pm_emit *out)
{
    out->count = 0;

    if ((now_usec - pm->last_heartbeat_usec) >= PM_HEARTBEAT_INTERVAL_USEC) {
        emit_heartbeat(pm, out);
        pm->last_heartbeat_usec = now_usec;
    }
}
