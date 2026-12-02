# 05: Activation and the shared resource pool

**What to build:** Activating an armed Function spends something, and the payload visibly runs out. The
bomb's single unit is shared by both its Modes, so firing it through command-detonate leaves proximity
with nothing to spend either. Rearming the store visibly refills it.

**Blocked by:** 04 (Per-Function arming).

**Status:** ready-for-agent

- [ ] A resource is a pool scoped to the payload and its instance epoch, identified by resource id, not a
      per-Function quantity.
- [ ] Activating an armed Function decrements the shared pool; both Modes of the bomb draw on one unit.
- [ ] Spending the last unit reports an exhausted pool with a zero remaining count and moves the Function
      to completed.
- [ ] Neither a reset nor a state change replenishes a spent unit; only a changed replenishment epoch
      does, and the new epoch is carried in the pool report.
- [ ] A pool report carries capacity, remaining count and replenishment epoch.
- [ ] A pool report is emitted under every Function that advertises the resource capability, so a
      Function-scoped query always answers.
- [ ] A client can deduplicate those repeated reports on resource id.
- [ ] Pool reports never file the pool under a Function selector of zero, since zero means unknown in a
      report rather than payload-level.
- [ ] A stop arriving while the Function is activating ends that operation as preempted, naming the cause
      and, where the stop came over the link, identifying who sent it.
- [ ] Both deactivate and disarm act as that stop: a deactivate leaves the Function armed, a disarm takes it
      to disarmed, and neither reverses an activation that has already completed.
- [ ] An activation against a completed, spent Function is refused with a wrong-state result naming the
      exhausted condition.
