/* Payload Manager events (issue #33): bound events, the retransmit
 * ring and REQUEST_EVENT recovery. */

#include "payload_manager_priv.h"

#include <string.h>

void pm_events_wire_channel(struct payload_manager *pm)
{
    pm_channel_attach_signing(pm);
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
bool pm_row_sends_events(const struct payload_manager *pm)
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
void pm_emit_bound_event(struct payload_manager *pm, uint8_t fn_index,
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
void pm_emit_current_event_sequence(struct payload_manager *pm,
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
void pm_handle_request_event(struct payload_manager *pm,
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
