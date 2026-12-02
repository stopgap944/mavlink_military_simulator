# 06: Safe separation inhibit and its countdown

**What to build:** The window between activation and the moment arming becomes available again is reported
as a reason the payload is holding, with a live countdown the operator can watch. Arming before the window
closes is refused, and the refusal carries why.

**Blocked by:** 03 (Interval and request rule table), 05 (Activation and the shared resource pool).

**Status:** ready-for-agent

- [ ] Two named inhibit records are reported: the safe separation timer and link loss.
- [ ] The safe separation timer carries a linked remaining-time measurement in seconds with the
      remaining-until-clear role.
- [ ] A measurement value is sent only on request or on schedule, so the live countdown requires the
      client to install a stream rule; the ticket proves the countdown streams once a rule exists.
- [ ] An arming request refused during the window names an inhibited result rather than a bare
      unavailability.
- [ ] A countdown reaching zero does not by itself clear the inhibition; only a current report showing
      clear does, so a stale or lost report cannot falsely signal readiness.
- [ ] The inhibit records carry stable identifiers that the contract names, since the catalogue that would
      otherwise define them is absent.
- [ ] The inhibition axis stays independent of availability, health and data quality: an inhibited payload
      still reports its own state on the other axes.
- [ ] Link loss raises its own inhibit record and clears when the link returns.
