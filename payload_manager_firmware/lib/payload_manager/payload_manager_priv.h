#pragma once

/* Payload Manager module-internal interface: the definitions and declarations
 * the module's own .c files share, not part of the public API. A board
 * includes payload_manager.h and sees none of this; only the module's files
 * include this one.
 *
 * The module is one seam (struct payload_manager) told in files by concern:
 *   payload_manager.c  instance lifecycle, the tick, the heartbeat mirror,
 *                      inbound dispatch
 *   pm_tables.c        the shipped payload tables and their profile entries
 *   pm_reports.c       the record emitters, the Renewal duty, the inhibit
 *                      records, the Safe separation timer
 *   pm_faults.c        the seeded fault timer (bench persona, PGM_BENCH)
 *   pm_streaming.c     stream rules, report routes, output-path capacity,
 *                      the inbound commands
 *   pm_operations.c    the operation request and cancellation exchange, its
 *                      records, PROFILE requests, run advancement
 *   pm_catalogue.c     the served documents and the read-only FTP server
 *   pm_events.c        bound events, the retransmit ring, REQUEST_EVENT
 *
 * A declaration below says only who owns the definition (the file it groups
 * under); the contract each one keeps lives beside the definition. */

#include "payload_manager.h"

/* The library's channel state is per translation unit, and each unit's pack
 * calls sign from that unit's copy. payload_manager_init points every file
 * that packs at the manager's signing state through this: it runs in each
 * unit that calls it, so it attaches that unit's own copy. */
static inline void pm_channel_attach_signing(struct payload_manager *pm)
{
    mavlink_status_t *status = mavlink_get_channel_status(MAVLINK_COMM_0);
    status->signing = &pm->signing;
    status->signing_streams = &pm->signing_streams;
}

/* Defined in each file that packs, one line apiece; payload_manager_init
 * calls them all so every emitting unit is attached before any frame is. */
void pm_reports_wire_channel(struct payload_manager *pm);
void pm_streaming_wire_channel(struct payload_manager *pm);
void pm_operations_wire_channel(struct payload_manager *pm);
void pm_catalogue_wire_channel(struct payload_manager *pm);
void pm_events_wire_channel(struct payload_manager *pm);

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

/* The served documents, named once: the FTP server serves these names and
 * URIs, and the metadata command answers with them. */
#define PM_CATALOGUE_NAME "payload_catalogue.json"
#define PM_METADATA_NAME "COMPONENT.metadata"
#define PM_EVENTS_NAME "EVENTS.metadata"
#define PM_CATALOGUE_URI "mftp:///" PM_CATALOGUE_NAME
#define PM_METADATA_URI "mftp:///" PM_METADATA_NAME
#define PM_EVENTS_URI "mftp:///" PM_EVENTS_NAME

/* One inhibit record's descriptor: the table defined beside the emitters in
 * pm_reports.c is read by every file that walks the records. */
struct pm_inhibit_descriptor {
    uint16_t inhibit_id;
    uint8_t reason; /* PAYLOAD_INHIBIT_REASON the record names */
};

extern const struct pm_inhibit_descriptor
    pm_inhibit_descriptors[PM_INHIBIT_COUNT];

/* ---- payload_manager.c ---- */
bool pm_function_can_be_armed(const struct pm_function_config *fn);
void pm_note_change(struct payload_manager *pm, uint8_t fn_index,
                    uint8_t source, uint8_t requester_sys,
                    uint8_t requester_comp, uint64_t now_usec);
void pm_refresh_signing_clock(struct payload_manager *pm, uint64_t now_usec);
bool pm_self_activation_may_act(const struct payload_manager *pm,
                             uint8_t fn_index);

/* ---- pm_reports.c ---- */
void pm_close_safe_separation(struct payload_manager *pm, uint64_t now_usec,
                           struct pm_emit *out);
void pm_copy_label(char *dst, size_t dst_len, const char *src);
uint8_t pm_emit_inhibit_renewals(struct payload_manager *pm, uint64_t now_usec,
                              struct pm_emit *out);
void pm_emit_inhibit_reports(struct payload_manager *pm, uint16_t inhibit_id,
                          uint64_t now_usec, struct pm_emit *out);
void pm_emit_inhibit_reports_filtered(struct payload_manager *pm,
                                   uint16_t inhibit_id,
                                   uint16_t function_selector,
                                   uint64_t now_usec, struct pm_emit *out);
void pm_emit_measurement_reports(struct payload_manager *pm,
                              uint16_t function_selector,
                              uint64_t now_usec, struct pm_emit *out);
void pm_emit_payload_info(const struct payload_manager *pm, uint8_t fn_index,
                       uint64_t now_usec, struct pm_emit *out);
void pm_emit_payload_resource(struct payload_manager *pm, uint8_t fn_index,
                           uint64_t now_usec, struct pm_emit *out);
void pm_emit_payload_state(struct payload_manager *pm, uint8_t fn_index,
                        uint64_t now_usec, struct pm_emit *out);
void pm_emit_raised_inhibit_reports(struct payload_manager *pm,
                                uint16_t function_selector,
                                uint16_t record_selector,
                                uint64_t now_usec, struct pm_emit *out);
uint8_t pm_emit_renewals(struct payload_manager *pm, uint64_t now_usec,
                      struct pm_emit *out);
bool pm_function_advertises_resource(const struct pm_function_config *fn);
bool pm_open_safe_separation(struct payload_manager *pm, uint64_t now_usec);
#if PGM_BENCH
bool pm_fault_active(const struct pm_fault_state *fault);
#endif
bool pm_inhibit_holds(const struct payload_manager *pm);
void pm_refresh_replenishment(struct payload_manager *pm, uint64_t now_usec);
uint64_t pm_scaled_duration_usec(const struct pm_config *cfg,
                                 uint32_t duration_usec);
void pm_renewal_on_change(struct payload_manager *pm, uint8_t fn_index,
                       uint64_t now_usec);

/* ---- pm_faults.c ---- */
#if PGM_BENCH
void pm_fault_state_init(struct payload_manager *pm);
uint8_t pm_run_faults(struct payload_manager *pm, uint64_t now_usec,
                      struct pm_emit *out);
#endif

/* ---- pm_streaming.c ---- */
bool pm_command_for_this_manager(const struct payload_manager *pm,
                              uint8_t target_system,
                              uint8_t target_component);
void pm_emit_route_catalogue_status(struct payload_manager *pm,
                                 const struct pm_selector_tuple *sel,
                                 uint64_t now_usec, uint8_t renewed_mask,
                                 uint8_t requester_sysid,
                                 uint8_t requester_compid,
                                 struct pm_emit *out);
void pm_emit_route_info(struct payload_manager *pm,
                     const struct pm_selector_tuple *sel,
                     uint64_t now_usec, uint8_t renewed_mask,
                     uint8_t requester_sysid, uint8_t requester_compid,
                     struct pm_emit *out);
void pm_emit_scheduled_reports(struct payload_manager *pm, uint64_t now_usec,
                            uint8_t renewed_mask, struct pm_emit *out);
void pm_handle_command_int(const struct payload_manager *pm,
                        const mavlink_message_t *msg, struct pm_emit *out);
void pm_handle_command_long(struct payload_manager *pm,
                         const mavlink_message_t *msg, uint64_t now_usec,
                         struct pm_emit *out);
bool pm_pass_rule_schedules_record(const struct payload_manager *pm,
                                uint16_t function_id,
                                uint16_t record_id);
void pm_run_capacity(struct payload_manager *pm, uint64_t now_usec,
                     struct pm_emit *out);
bool pm_selector_matches(uint16_t selector, uint16_t id);

/* ---- pm_operations.c ---- */
void pm_emit_operation_status(const struct payload_manager *pm,
                           const struct pm_operation_record *rec,
                           uint8_t target_sys, uint8_t target_comp,
                           uint64_t now_usec, uint64_t cancel_time_usec,
                           uint8_t stage, uint16_t result,
                           struct pm_emit *out);
void pm_handle_operation_cancel(struct payload_manager *pm,
                             const mavlink_message_t *msg, uint64_t now_usec,
                             struct pm_emit *out);
void pm_handle_operation_request(struct payload_manager *pm,
                              const mavlink_message_t *msg,
                              uint64_t now_usec, struct pm_emit *out);
uint8_t pm_advance_activations(struct payload_manager *pm, uint64_t now_usec,
                               struct pm_emit *out);

/* ---- pm_catalogue.c ---- */
void pm_build_catalogue_document(struct payload_manager *pm);
void pm_build_events_document(struct payload_manager *pm);
void pm_build_general_metadata(struct payload_manager *pm);
void pm_emit_catalogue_status(struct payload_manager *pm,
                           uint64_t now_usec, uint8_t requester_sysid,
                           uint8_t requester_compid, struct pm_emit *out);
void pm_handle_ftp(struct payload_manager *pm, const mavlink_message_t *msg,
                struct pm_emit *out);

/* ---- pm_events.c ---- */
void pm_emit_bound_event(struct payload_manager *pm, uint8_t fn_index,
                      uint16_t event_id, uint8_t log_levels,
                      uint64_t now_usec, struct pm_emit *out);
void pm_emit_current_event_sequence(struct payload_manager *pm,
                                 uint64_t now_usec, struct pm_emit *out);
void pm_handle_request_event(struct payload_manager *pm,
                          const mavlink_message_t *msg,
                          struct pm_emit *out);
bool pm_row_sends_events(const struct payload_manager *pm);
