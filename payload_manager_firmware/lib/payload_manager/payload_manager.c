/* Payload Manager core: instance lifecycle, the tick, the heartbeat mirror
 * and inbound message dispatch. The module's other concerns live in the
 * sibling files named at the top of payload_manager_priv.h. */

#include "payload_manager_priv.h"

#include <string.h>

/* CONTROL_STATUS (id 512) is a development.xml message, and military.xml
 * includes only common.xml, so it is absent from this build's generated
 * dialect: the message id and the fields the manager needs are named here and
 * read from the raw payload (§ Operator Control). The wire layout is flags at
 * 0, gcs_main at 1, and the ten gcs_secondary system ids at 2, twelve bytes
 * in all; the SYSTEM_MANAGER bit marks the system manager's own status. */
#define PM_MSG_ID_CONTROL_STATUS         512
#define PM_CONTROL_STATUS_LEN            12
#define PM_CONTROL_STATUS_SYSTEM_MANAGER 0x01

/* Whether a Function can be armed at all. § Lifecycle Preconditions keys the
 * ACTIVATE precondition off exactly this ("on a function that can report
 * ARMED" | ARMED, "on a function that cannot report ARMED" | INACTIVE), and
 * PAYLOAD_ACTIVATION_STATE keys the resting state off it too ("Use DISARMED for
 * an armable function in its safe state", INACTIVE for "a non-armable function
 * that is waiting to operate"). Every Function on the shipped rows advertises
 * ARM, so this reads true for all of them today. */
bool pm_function_can_be_armed(const struct pm_function_config *fn)
{
    return (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_ARM) != 0;
}

/* The state a Function with no arming to hold rests in — the safe state of a
 * row that never has an ARMED to lose. */
static uint8_t resting_activation_state(const struct pm_function_config *fn)
{
    return pm_function_can_be_armed(fn) ? PAYLOAD_ACTIVATION_STATE_DISARMED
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
bool pm_self_activation_may_act(const struct payload_manager *pm,
                             uint8_t fn_index)
{
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    if (fn->self_activation_delay_usec == 0 ||
        (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_SELF_ACTIVATING) == 0) {
        return false;
    }
    switch (pm->functions[fn_index].activation_state) {
    case PAYLOAD_ACTIVATION_STATE_ARMED:
        return pm_function_can_be_armed(fn);
    case PAYLOAD_ACTIVATION_STATE_INACTIVE:
        return !pm_function_can_be_armed(fn);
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
     * calls that sign live in this one and in the sibling files that emit:
     * point this unit's channel at the manager's signing state so outbound
     * frames carry the signature. The board points the parsing unit's
     * channel at the same state. */
    mavlink_status_t *status = mavlink_get_channel_status(MAVLINK_COMM_0);
    status->signing = &pm->signing;
    status->signing_streams = &pm->signing_streams;
    pm_reports_wire_channel(pm);
    pm_streaming_wire_channel(pm);
    pm_operations_wire_channel(pm);
    pm_catalogue_wire_channel(pm);
    pm_events_wire_channel(pm);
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
    pm_build_catalogue_document(pm);
    pm_build_general_metadata(pm);
    pm_build_events_document(pm);
}

/* The signing timestamp rides the same monotonic clock the reports stamp:
 * every entry point reloads it from now_usec, but never moves it backwards —
 * mavlink_sign_packet increments it per signed packet, and a peer judges a
 * repeated wire timestamp a replay. */
void pm_refresh_signing_clock(struct payload_manager *pm, uint64_t now_usec)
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
        pm_emit_operation_status(pm, r, r->target_system_id, r->target_component_id,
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
void pm_note_change(struct payload_manager *pm, uint8_t fn_index,
                    uint8_t source, uint8_t requester_sys,
                    uint8_t requester_comp, uint64_t now_usec)
{
    struct pm_function_state *st = &pm->functions[fn_index];
    st->change_source = source;
    st->change_requester_system_id = requester_sys;
    st->change_requester_component_id = requester_comp;
    st->self_due_usec =
        pm_self_activation_may_act(pm, fn_index)
            ? now_usec + pm_scaled_duration_usec(
                             pm->cfg,
                             pm->cfg->functions[fn_index].self_activation_delay_usec)
            : 0;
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
    pm_emit_route_catalogue_status(pm, &sel, now_usec, 0, 0, 0, out);
    sel.message_id = MAVLINK_MSG_ID_PAYLOAD_INFO;
    pm_emit_route_info(pm, &sel, now_usec, 0, 0, 0, out);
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
        if (!pm_self_activation_may_act(pm, i) || st->self_due_usec == 0) {
            continue;
        }
#if PGM_BENCH
        if (pm_fault_active(&pm->fault_state)) {
            continue;
        }
#endif
        if (pm_function_advertises_resource(fn) && pm->pool.remaining_count == 0) {
            continue; /* nothing to spend: the act is refused as a request would be */
        }
        if (now_usec < st->self_due_usec) {
            continue;
        }
        if (pm_function_advertises_resource(fn)) {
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
        pm_emit_payload_state(pm, i, now_usec, out);
        if (pm_function_advertises_resource(fn)) {
            pm_emit_payload_resource(pm, i, now_usec, out);
        }
        if (pm_open_safe_separation(pm, now_usec)) {
            pm_emit_inhibit_reports(pm, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER,
                                 now_usec, out);
        }
        pm_renewal_on_change(pm, i, now_usec);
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
        pm_emit_current_event_sequence(pm, now_usec, out);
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
    pm_close_safe_separation(pm, now_usec, out);
    reported_mask |= pm_emit_renewals(pm, now_usec, out);
    /* The inhibit records renew on the same duty and the same reserve, and
     * their bits join the ones the change reports above set, so a due rule
     * takes whichever copy went out first; a tick that sent neither leaves
     * the mask clear for the scheduled pass below. */
    pm->reported_inhibit_mask |= pm_emit_inhibit_renewals(pm, now_usec, out);

    /* Capacity is checked against the configured numbers on every tick, so
     * a fall in the row's budget suspends on this tick and a recovery
     * resumes on it, each with its rate-limited STATUSTEXT. The renewals
     * above already ran: they ride the reserve and no suspension touches
     * them. The scheduled pass below sees the suspended set, so a rule that
     * just went under sends nothing this tick either. */
    pm_run_capacity(pm, now_usec, out);

    pm_emit_scheduled_reports(pm, now_usec, reported_mask, out);
}

void payload_manager_select_function(struct payload_manager *pm,
                                     uint16_t function_id)
{
    pm->selected_function_id = function_id;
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
        pm_handle_command_long(pm, msg, now_usec, out);
        break;
    case MAVLINK_MSG_ID_COMMAND_INT:
        pm_handle_command_int(pm, msg, out);
        break;
    case MAVLINK_MSG_ID_TIMESYNC:
        handle_timesync(pm, msg, now_usec, out);
        break;
    case MAVLINK_MSG_ID_PAYLOAD_OPERATION_REQUEST:
        pm_handle_operation_request(pm, msg, now_usec, out);
        break;
    case MAVLINK_MSG_ID_PAYLOAD_OPERATION_CANCEL:
        pm_handle_operation_cancel(pm, msg, now_usec, out);
        break;
    case MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL:
        pm_handle_ftp(pm, msg, out);
        break;
    case MAVLINK_MSG_ID_REQUEST_EVENT:
        pm_handle_request_event(pm, msg, out);
        break;
    case PM_MSG_ID_CONTROL_STATUS:
        handle_control_status(pm, msg);
        break;
    default:
        break;
    }
}
