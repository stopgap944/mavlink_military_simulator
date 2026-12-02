# 13: Bench-link verification

**What to build:** The board layer, which no unit test covers, is accepted by observation: a capture of the
connector is compared against the intended wire surface, including the traffic this device deliberately
does not send, and a reboot is seen to drop and restore the link.

**Blocked by:** 09 (Fault injection), 10 (Firearm and dropper land as data), 11 (Signing behind a
default-off switch), 12 (ESAD off the connector).

**Status:** ready-for-agent

- [ ] A captured log of the connector for a bomb run contains exactly the intended message set, with no
      message missing and none unexpected.
- [ ] A capture for a firearm run and for a dropper run confirm the same surface with their own Functions
      and counts.
- [ ] The deliberately-not-sent list is verified absent: catalogue and component metadata exchange, events,
      operator control and control status, typed profile traffic.
- [ ] A real reboot appears in the capture as a link drop followed by a return, and the instance epoch
      moves forward across the gap.
- [ ] A fault run shows the fault expressed across health, availability and an inhibit record on the wire,
      not only in the core's state.
- [ ] Any gap found is either fixed or written into the contract as a known deviation, with the choice
      recorded in this ticket.
