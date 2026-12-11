/* Payload Manager seeded faults: the bench persona's injected
 * misbehaviour, its strike and clear, and the Fail-safe's restart demand. */

#include "payload_manager_priv.h"

#include <string.h>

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

void pm_fault_state_init(struct payload_manager *pm)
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
        pm_emit_payload_state(pm, i, now_usec, out);
        pm_renewal_on_change(pm, i, now_usec);
        reported_mask |= (uint8_t)(1u << i);
    }
    pm_emit_inhibit_reports(pm, PM_INHIBIT_ID_FAULT, now_usec, out);
    return reported_mask;
}

uint8_t pm_run_faults(struct payload_manager *pm, uint64_t now_usec,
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
        pm_emit_bound_event(pm, 0, PM_EVENT_SUB_FAULT_CLEARED,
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
    pm_emit_bound_event(pm, 0, PM_EVENT_SUB_FAULT_RAISED,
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
