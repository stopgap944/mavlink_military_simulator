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
        /* Codeword enums: 0 means UNKNOWN, so the boot state must be written. */
        pm->functions[i].activation_state = PAYLOAD_ACTIVATION_STATE_DISARMED;
    }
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

/* ---- Stubs for later tickets ----
 * Epochs: the epoch ticket persists the instance epoch and bumps the manager
 * epoch on restart; both stay at their first-instance value here.
 * Activation state: the arming ticket adds per-Function state on the ladder;
 * every Function boots DISARMED until then. */
#define PM_STUB_INSTANCE_EPOCH 1ULL
#define PM_STUB_MANAGER_EPOCH 1ULL

/* custom_mode mirrors the most advanced activation state across the
 * Functions: the ladder codewords rise with ladder position, so the numeric
 * maximum is the furthest-advanced Function. A convenience for a generic
 * ground station, not an authority. */
static uint32_t pm_mirror_activation_state(const struct payload_manager *pm)
{
    uint32_t mirror = PAYLOAD_ACTIVATION_STATE_DISARMED;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (pm->functions[i].activation_state > mirror) {
            mirror = pm->functions[i].activation_state;
        }
    }
    return mirror;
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

static void emit_payload_info(const struct payload_manager *pm, uint8_t fn_index,
                              uint64_t now_usec, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    mavlink_payload_info_t info;
    memset(&info, 0, sizeof(info));
    info.observation_time_usec = now_usec;
    info.instance_epoch = PM_STUB_INSTANCE_EPOCH;
    info.capability_flags = fn->capability_flags;
    info.payload_id = pm->cfg->payload_id;
    info.function_id = fn->function_id;
    info.function_type = fn->function_type;
    info.original_system_id = pm->cfg->system_id;
    info.original_component_id = pm->cfg->component_id;
    info.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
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
    state.observation_time_usec = now_usec;
    state.instance_epoch = PM_STUB_INSTANCE_EPOCH;
    state.report_sequence = ++st->report_sequence;
    state.valid_for_msec = fn->valid_for_msec;
    state.payload_id = pm->cfg->payload_id;
    state.function_id = fn->function_id;
    state.original_system_id = pm->cfg->system_id;
    state.original_component_id = pm->cfg->component_id;
    state.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    state.availability = PAYLOAD_AVAILABILITY_AVAILABLE;
    state.activation_state = st->activation_state;
    state.health = PAYLOAD_HEALTH_NOMINAL;
    state.data_quality = PAYLOAD_DATA_QUALITY_NOMINAL;
    state.self_activation =
        (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING) != 0
            ? PAYLOAD_SELF_ACTIVATION_ENABLED
            : PAYLOAD_SELF_ACTIVATION_DISABLED;
    mavlink_msg_payload_state_encode(pm->cfg->system_id, pm->cfg->component_id,
                                     &out->msgs[out->count++], &state);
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
    cs.manager_epoch = PM_STUB_MANAGER_EPOCH;
    cs.observation_time_usec = now_usec;
    cs.report_sequence = ++pm->catalogue_report_sequence;
    /* request_id and session_id stay 0: no catalogue session exists here. */
    cs.payload_count = 1;
    cs.function_count = pm->cfg->function_count;
    cs.original_system_id = pm->cfg->system_id;
    cs.original_component_id = pm->cfg->component_id;
    cs.requester_system_id = requester_sysid;
    cs.requester_component_id = requester_compid;
    cs.catalogue_state = PAYLOAD_CATALOGUE_STATE_UNAVAILABLE;
    cs.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    /* definition_manifest_sha256 stays all-zero: the manifest is unfilled. */
    cs.target_system = requester_sysid;
    cs.target_component = requester_compid;
    mavlink_msg_payload_catalogue_status_encode(pm->cfg->system_id,
                                                pm->cfg->component_id,
                                                &out->msgs[out->count++], &cs);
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

static void handle_command_long(struct payload_manager *pm,
                                const mavlink_message_t *msg, uint64_t now_usec,
                                struct pm_emit *out)
{
    mavlink_command_long_t cmd;
    mavlink_msg_command_long_decode(msg, &cmd);

    if (cmd.target_system != 0 && cmd.target_system != pm->cfg->system_id) {
        return;
    }
    if (cmd.target_component != 0 && cmd.target_component != pm->cfg->component_id) {
        return;
    }

    if (cmd.command == MAV_CMD_REQUEST_MESSAGE) {
        uint32_t requested = (uint32_t)cmd.param1;
        uint16_t payload_selector = (uint16_t)cmd.param2;
        uint16_t function_selector = (uint16_t)cmd.param3;
        bool can_produce = requested == MAVLINK_MSG_ID_PAYLOAD_INFO ||
                           requested == MAVLINK_MSG_ID_PAYLOAD_STATE ||
                           requested == MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS;

        if (!can_produce) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_UNSUPPORTED,
                             msg->sysid, msg->compid, out);
            return;
        }

        if (requested == MAVLINK_MSG_ID_PAYLOAD_INFO) {
            for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
                if (!selector_matches(payload_selector, pm->cfg->payload_id)) {
                    break;
                }
                if (!selector_matches(function_selector,
                                      pm->cfg->functions[i].function_id)) {
                    continue;
                }
                emit_payload_info(pm, i, now_usec, out);
            }
        } else if (requested == MAVLINK_MSG_ID_PAYLOAD_STATE) {
            for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
                if (!selector_matches(payload_selector, pm->cfg->payload_id)) {
                    break;
                }
                if (!selector_matches(function_selector,
                                      pm->cfg->functions[i].function_id)) {
                    continue;
                }
                emit_payload_state(pm, i, now_usec, out);
            }
        } else if (requested == MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) {
            if (selector_matches(payload_selector, pm->cfg->payload_id)) {
                emit_catalogue_status(pm, now_usec, msg->sysid, msg->compid, out);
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

void payload_manager_tick(struct payload_manager *pm, uint64_t now_usec,
                          struct pm_emit *out)
{
    out->count = 0;
    pm_refresh_signing_clock(pm, now_usec);

    if ((now_usec - pm->last_heartbeat_usec) >= PM_HEARTBEAT_INTERVAL_USEC) {
        emit_heartbeat(pm, out);
        pm->last_heartbeat_usec = now_usec;
    }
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
    mavlink_msg_timesync_pack(pm->cfg->system_id, pm->cfg->component_id,
                              &out->msgs[out->count++],
                              ts.ts1, (int64_t)(now_usec * 1000ULL));
}

void payload_manager_handle_message(struct payload_manager *pm,
                                    const mavlink_message_t *msg,
                                    uint64_t now_usec, struct pm_emit *out)
{
    out->count = 0;
    pm_refresh_signing_clock(pm, now_usec);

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
    case MAVLINK_MSG_ID_TIMESYNC:
        handle_timesync(pm, msg, now_usec, out);
        break;
    default:
        break;
    }
}
