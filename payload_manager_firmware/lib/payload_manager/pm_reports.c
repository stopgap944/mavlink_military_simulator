/* Payload Manager reports: the record emitters, the Renewal duty, the
 * inhibit records and the Safe separation timer. */

#include "payload_manager_priv.h"

#include <string.h>

void pm_reports_wire_channel(struct payload_manager *pm)
{
    pm_channel_attach_signing(pm);
}

void pm_copy_label(char *dst, size_t dst_len, const char *src)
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

void pm_emit_payload_info(const struct payload_manager *pm, uint8_t fn_index,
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
    pm_copy_label(info.payload_label, MAVLINK_MSG_PAYLOAD_INFO_FIELD_PAYLOAD_LABEL_LEN,
               pm->cfg->payload_label);
    pm_copy_label(info.function_label, MAVLINK_MSG_PAYLOAD_INFO_FIELD_FUNCTION_LABEL_LEN,
               fn->function_label);
    mavlink_msg_payload_info_encode(pm->cfg->system_id, pm->cfg->component_id,
                                    &out->msgs[out->count++], &info);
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
bool pm_fault_active(const struct pm_fault_state *fault)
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
 * § Report Renewal and Display lists the three conditions the manager keeps a
 * function's PAYLOAD_STATE current through, and the tail applies only once the
 * function "leaves these conditions". The live rungs keep the duty running for
 * everyone, and UNKNOWN is one of them "for a function that can report ARMED
 * or ACTIVE" — the dialect puts that ability on the row's flags, since a
 * function that can report ARMED advertises DISARM and one that can report
 * ACTIVE advertises DEACTIVATE (PAYLOAD_CAPABILITY_FLAGS); the flags can
 * overstate the ability but never understate it, so the worst case is a report
 * kept fresher than the clause asks. A Function advertising PROTECTIVE keeps
 * the duty through its resting states, DISARMED, INACTIVE, COMPLETED and
 * UNKNOWN included, "whether or not the vehicle is airborne", because a Client
 * can never tell when that protection is relied on; and one advertising
 * SELF_ACTIVATING never leaves one of the conditions at all — "it advertises
 * SELF_ACTIVATING, in any state" — because a Client can never tell when it
 * means to act on its own. The tail still ends the duty for a Function that
 * answers none of the three. */
static bool renewal_duty_is_open(const struct pm_function_config *fn,
                                 uint8_t activation_state)
{
    if (activation_state_is_live(activation_state)) {
        return true;
    }
    if (activation_state == PAYLOAD_ACTIVATION_STATE_UNKNOWN &&
        (fn->capability_flags &
         (PAYLOAD_CAPABILITY_FLAGS_DISARM |
          PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE)) != 0) {
        return true;
    }
    if ((fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) != 0 &&
        (activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED ||
         activation_state == PAYLOAD_ACTIVATION_STATE_INACTIVE ||
         activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED ||
         activation_state == PAYLOAD_ACTIVATION_STATE_UNKNOWN)) {
        return true;
    }
    return (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING) != 0;
}

/* Any state change re-anchors the renewal duty at the moment of the change:
 * indefinitely while the new state keeps the duty open (renewal_duty_is_open),
 * for the tail window after it. */
void pm_renewal_on_change(struct payload_manager *pm, uint8_t fn_index,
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

void pm_emit_payload_state(struct payload_manager *pm, uint8_t fn_index,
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
        pm_self_activation_may_act(pm, fn_index)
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
bool pm_function_advertises_resource(const struct pm_function_config *fn)
{
    return (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) != 0;
}

void pm_emit_payload_resource(struct payload_manager *pm, uint8_t fn_index,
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
void pm_refresh_replenishment(struct payload_manager *pm, uint64_t now_usec)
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
            pm_renewal_on_change(pm, i, now_usec);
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
const struct pm_inhibit_descriptor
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
bool pm_inhibit_holds(const struct payload_manager *pm)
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
void pm_emit_inhibit_reports_filtered(struct payload_manager *pm,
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
        if (pm_selector_matches(function_selector, pm->cfg->functions[i].function_id) &&
            function_advertises_inhibit(&pm->cfg->functions[i]) &&
            pm_pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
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
        if (!pm_selector_matches(function_selector, pm->cfg->functions[i].function_id) ||
            !function_advertises_inhibit(&pm->cfg->functions[i]) ||
            !pm_pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                        inhibit_id)) {
            continue;
        }
        emit_inhibit_record(pm, i, inhibit_id, report_sequence, now_usec, out);
    }
}

void pm_emit_inhibit_reports(struct payload_manager *pm, uint16_t inhibit_id,
                          uint64_t now_usec, struct pm_emit *out)
{
    pm_emit_inhibit_reports_filtered(pm, inhibit_id, 0, now_usec, out);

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
void pm_emit_raised_inhibit_reports(struct payload_manager *pm,
                                uint16_t function_selector,
                                uint16_t record_selector,
                                uint64_t now_usec, struct pm_emit *out)
{
    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
        if (!pm->inhibits[i].raised ||
            !pm_selector_matches(record_selector,
                              pm_inhibit_descriptors[i].inhibit_id)) {
            continue;
        }
        if (pm->pass_rule != NULL && ((pm->reported_inhibit_mask >> i) & 1u) != 0) {
            continue; /* a renewal or change already sent this record */
        }
        pm_emit_inhibit_reports_filtered(pm,
                                      pm_inhibit_descriptors[i].inhibit_id,
                                      function_selector, now_usec, out);
    }
}

/* The countdown the safe separation timer links: remaining seconds until
 * the window's end, 0 at the end instant itself. It exists only while the
 * window holds — after the clear there is nothing left to count — and its
 * value goes out on request or on schedule, never as a change. */
void pm_emit_measurement_reports(struct payload_manager *pm,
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
        if (pm_selector_matches(function_selector, fn->function_id) &&
            (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT) != 0 &&
            pm_pass_rule_schedules_record(pm, fn->function_id,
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
        if (!pm_selector_matches(function_selector, fn->function_id) ||
            (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_MEASUREMENT) == 0 ||
            !pm_pass_rule_schedules_record(pm, fn->function_id,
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
uint64_t pm_scaled_duration_usec(const struct pm_config *cfg,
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
bool pm_open_safe_separation(struct payload_manager *pm, uint64_t now_usec)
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
void pm_close_safe_separation(struct payload_manager *pm, uint64_t now_usec,
                           struct pm_emit *out)
{
    struct pm_inhibit_record *sep = &pm->inhibits[PM_INHIBIT_SAFE_SEPARATION];
    if (sep->raised && sep->active && now_usec > sep->until_usec) {
        sep->active = false;
        pm_emit_inhibit_reports(pm, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, now_usec, out);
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
    pm_emit_inhibit_reports(pm, PM_INHIBIT_ID_LINK_LOSS, now_usec, out);
}

/* Run the renewal duty for this tick and return a bitmask of the Function
 * indices whose state report was just emitted, so the scheduled pass can see
 * that a due PAYLOAD_STATE rule is already answered. */
uint8_t pm_emit_renewals(struct payload_manager *pm, uint64_t now_usec,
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
        pm_emit_payload_state(pm, i, now_usec, out);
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
uint8_t pm_emit_inhibit_renewals(struct payload_manager *pm, uint64_t now_usec,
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
        pm_emit_inhibit_reports_filtered(pm, pm_inhibit_descriptors[i].inhibit_id, 0,
                                      now_usec, out);
        rec->next_renewal_usec = now_usec + half_valid_for_usec;
        renewed_mask |= (uint8_t)(1u << i);
    }
    return renewed_mask;
}
