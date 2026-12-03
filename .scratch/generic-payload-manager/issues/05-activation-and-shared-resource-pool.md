# 05: Activation and the shared resource pool

**What to build:** Activating an armed Function spends something, and the payload visibly runs out. The
bomb's single unit is shared by both its Modes, so firing it through command-detonate leaves proximity
with nothing to spend either. Rearming the store visibly refills it.

**Blocked by:** 04 (Per-Function arming).

**Status:** done — implemented and merged in 42d7f59; payload-scoped resource pool spent by activation, with pool reports, exhaustion, replenishment and preemption

- [x] A resource is a pool scoped to the payload and its instance epoch, identified by resource id, not a
      per-Function quantity.
- [x] Activating an armed Function decrements the shared pool; both Modes of the bomb draw on one unit.
- [x] Spending the last unit reports an exhausted pool with a zero remaining count and moves the Function
      to completed.
- [x] Neither a reset nor a state change replenishes a spent unit; only a changed replenishment epoch
      does, and the new epoch is carried in the pool report.
- [x] A pool report carries capacity, remaining count and replenishment epoch.
- [x] A pool report is emitted under every Function that advertises the resource capability, so a
      Function-scoped query always answers.
- [x] A client can deduplicate those repeated reports on resource id.
- [x] Pool reports never file the pool under a Function selector of zero, since zero means unknown in a
      report rather than payload-level.
- [x] A stop arriving while the Function is activating ends that operation as preempted, naming the cause
      and, where the stop came over the link, identifying who sent it.
- [x] Both deactivate and disarm act as that stop: a deactivate leaves the Function armed, a disarm takes it
      to disarmed, and neither reverses an activation that has already completed.
- [x] An activation against a completed, spent Function is refused with a wrong-state result naming the
      exhausted condition.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on
by later tickets:

- **Replenishment arrives as configuration.** `pm_config.resource_replenishment_epoch` (the bomb starts
  at 1) is the board's observation of the loaded store; the core compares it at every tick and inbound
  message and refills on a change, lifting `COMPLETED` Functions to `DISARMED` — completion yields only
  to Replenishment. This is the shape ticket 08's "the core receives the epoch as configuration" reads
  against; the refill itself emits nothing, so change reporting stays the renewal ticket's.
- **The activation run is one board tick.** ACTIVATE against an armed Function spends the unit at
  request time (status EXECUTING/UNKNOWN, state ACTIVATING, a fresh pool report) and ends on the first
  tick strictly later than the request: `COMPLETED` if the pool holds nothing, otherwise back to `ARMED`
  for the next discrete activation. No activation-duration field exists yet; ticket 07 or 09 adds one
  as data if a run must outlast a tick.
- **Preemption does not refund.** The stop ends the run, not the spend: the unit stays spent and only a
  changed replenishment epoch returns it. The preempted status rides the activation's own key with stage
  CANCELLED and result PREEMPTED; the stop is answered separately under its own key. Verified against
  the generated tree: `PAYLOAD_OPERATION_STATUS` carries `preempting_system_id` and
  `preempting_component_id` in its base block (wire offsets 69/70) and `preempting_change_source` as its
  single extension (offset 135) — the note's field list holds.
- **Two deliberate readings, for the contract.** A stop that preempts a spent run leaves the Function
  `ARMED`/`DISARMED` per this ticket's wording even though the dialect's `COMPLETED` entry could argue
  the spent item makes it completed; and an activation refused for want of a unit reports
  WRONG_STATE (not INHIBITED) with a co-issued `PAYLOAD_RESOURCE` report naming `EXHAUSTED` — the same
  shape answers the completed, spent Function.
- **No sweep of the idle Mode.** Emptying the pool does not move a Function that merely shares it:
  proximity stays `ARMED`, reads `EXHAUSTED` from the pool report, and has its activation refused
  naming exhaustion. Ticket 10's shared magazine rides on this rule.
- **Resource reports now answer.** `REQUEST_MESSAGE` for `PAYLOAD_RESOURCE` (payload selector param 2,
  function selector param 3, zero wildcard) and installed interval rules both emit the pool report —
  one per advertising Function, the rule's record selector matching `resource_id` with zero as wildcard.
  `PM_MAX_OPERATION_RECORDS` stayed at 4; nothing here needs more.
