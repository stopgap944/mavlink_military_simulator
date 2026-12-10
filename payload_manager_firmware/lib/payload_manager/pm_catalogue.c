/* Payload Manager catalogue and File Transfer: the served documents,
 * their CRC status report and the read-only FTP server. */

#include "payload_manager_priv.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void pm_catalogue_wire_channel(struct payload_manager *pm)
{
    pm_channel_attach_signing(pm);
}

/* ---- The served catalogue document (issue #35) ----
 *
 * ADR-0005's follow-on item, in its minimum form: what ICD §4 and §5 fix
 * by hand — identity, the reverse-domain private type keys, the inhibit
 * records and the countdown measurement — becomes a JSON document each
 * build row generates from its own data, served byte-stable to a Client
 * that fetches it. The ICD stays the source of truth for what the
 * document says. */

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

void pm_build_catalogue_document(struct payload_manager *pm)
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
void pm_build_general_metadata(struct payload_manager *pm)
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

void pm_build_events_document(struct payload_manager *pm)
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

void pm_emit_catalogue_status(struct payload_manager *pm,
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

void pm_handle_ftp(struct payload_manager *pm, const mavlink_message_t *msg,
                struct pm_emit *out)
{
    mavlink_file_transfer_protocol_t ftp;
    mavlink_msg_file_transfer_protocol_decode(msg, &ftp);
    if (!pm_command_for_this_manager(pm, ftp.target_system,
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
