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
    for (uint8_t i = 0; i < cfg->function_count; i++) {
        /* Codeword enums: 0 means UNKNOWN, so the boot state must be written. */
        pm->functions[i].activation_state = PAYLOAD_ACTIVATION_STATE_DISARMED;
    }
    /* The operator input starts driving the first Function; selection is local
     * and emits nothing, so moving it later never arms or disarms. */
    if (cfg->function_count > 0) {
        pm->selected_function_id = cfg->functions[0].function_id;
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

void payload_manager_tick(struct payload_manager *pm, uint64_t now_usec,
                          struct pm_emit *out)
{
    out->count = 0;

    if ((now_usec - pm->last_heartbeat_usec) >= PM_HEARTBEAT_INTERVAL_USEC) {
        emit_heartbeat(pm, out);
        pm->last_heartbeat_usec = now_usec;
    }
}

void payload_manager_select_function(struct payload_manager *pm,
                                     uint16_t function_id, struct pm_emit *out)
{
    out->count = 0;
    pm->selected_function_id = function_id;
}

/* The capability a generic operation requires, 0 for an operation that is not
 * one of the generic set (PROFILE, NONE, an unrecognised value). Never compare
 * an operation value against a state or another enum: the codewords collide. */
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

/* Emit a PAYLOAD_OPERATION_STATUS echoing the record's correlation keys. The
 * stage and result are passed so the same record answers a fresh request, a
 * duplicate (UNKNOWN/DUPLICATE) and a cancel (recorded outcome, cancel time).
 * preempting_change_source is an extension; left UNKNOWN it trims off the wire
 * and a receiver reads it back as 0, so encode carries the whole struct. */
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
    s.current_instance_epoch = PM_STUB_INSTANCE_EPOCH;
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
    s.output_len = 0;     /* generic operations carry no output */
    s.target_system = target_sys;
    s.target_component = target_comp;
    s.requester_system_id = rec->requester_system_id;
    s.requester_component_id = rec->requester_component_id;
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

    int8_t fn_index = -1;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (pm->cfg->functions[i].function_id == req.function_id) {
            fn_index = i;
            break;
        }
    }
    if (fn_index < 0) {
        return;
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

    /* A resend on the same requester, session and request key is answered as a
     * duplicate and never re-runs the operation, so a lossy link cannot
     * double-answer or double-apply. */
    if (find_operation_record(pm, req.requester_system_id, req.requester_component_id,
                              req.session_id, req.request_id) >= 0) {
        emit_operation_status(pm, &rec, msg->sysid, msg->compid, now_usec, 0,
                              PAYLOAD_OPERATION_STAGE_UNKNOWN,
                              PAYLOAD_OPERATION_RESULT_DUPLICATE, out);
        return;
    }

    struct pm_function_state *st = &pm->functions[fn_index];
    uint32_t needed = capability_for_operation(req.operation);
    uint8_t stage;
    uint16_t result;
    bool report_state = false;

    if (needed == 0 || (pm->cfg->functions[fn_index].capability_flags & needed) == 0) {
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNSUPPORTED;
    } else if (req.operation == PAYLOAD_OPERATION_ACTIVATE &&
               st->activation_state != PAYLOAD_ACTIVATION_STATE_ARMED) {
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_WRONG_STATE;
    } else {
        /* Accepted. Arming moves the addressed Function on its own ladder and
         * nothing fans out; an already-satisfied request changes no state. The
         * real ACTIVATE run belongs to the activation ticket, so here an armed
         * Function is accepted without changing state. */
        if (req.operation == PAYLOAD_OPERATION_ARM &&
            st->activation_state != PAYLOAD_ACTIVATION_STATE_ARMED) {
            st->activation_state = PAYLOAD_ACTIVATION_STATE_ARMED;
            report_state = true;
        } else if (req.operation == PAYLOAD_OPERATION_DISARM &&
                   st->activation_state != PAYLOAD_ACTIVATION_STATE_DISARMED) {
            st->activation_state = PAYLOAD_ACTIVATION_STATE_DISARMED;
            report_state = true;
        }
        stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
        result = PAYLOAD_OPERATION_RESULT_SUCCESS;
    }
    rec.stage = stage;
    rec.result = result;

    emit_operation_status(pm, &rec, msg->sysid, msg->compid, now_usec, 0,
                          stage, result, out);
    if (report_state) {
        emit_payload_state(pm, (uint8_t)fn_index, now_usec, out);
    }

    pm->operation_records[pm->next_operation_record] = rec;
    pm->next_operation_record =
        (uint8_t)((pm->next_operation_record + 1) % PM_MAX_OPERATION_RECORDS);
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
        return;
    }
    const struct pm_operation_record *rec = &pm->operation_records[idx];
    if (rec->payload_id != cancel.payload_id || rec->function_id != cancel.function_id) {
        return;
    }

    /* Answer under the target's status key with the cancel's own time, carrying
     * the recorded outcome. Arming completes synchronously, so nothing is
     * undone; a running activation is the activation ticket's to preempt. */
    emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                          cancel.request_time_usec, rec->stage, rec->result, out);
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

    switch (msg->msgid) {
    case MAVLINK_MSG_ID_COMMAND_LONG:
        handle_command_long(pm, msg, now_usec, out);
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
    default:
        break;
    }
}
