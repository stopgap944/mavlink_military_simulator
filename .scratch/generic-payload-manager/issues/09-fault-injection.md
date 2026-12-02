# 09: Fault injection

**What to build:** The simulated payload misbehaves on a seeded timer so a surprising bench run can be
replayed exactly, in two classes: a fault that clears itself, and a fail-safe that holds until the payload
is restarted. A bench run can watch a client recover from one and fail again inside a single log.

**Blocked by:** 06 (Safe separation inhibit and its countdown), 08 (Epochs, persistence and restart).

**Status:** ready-for-agent

- [ ] Faults are triggered from a seeded source, so the same seed reproduces the same run.
- [ ] A self-clearing fault expires on a timer and the payload returns to service on its own.
- [ ] A fail-safe holds until restart and refuses operations while it holds.
- [ ] A fault is expressed across the state axes together: health, availability, and an inhibit record.
- [ ] An operation refused because of a fault names an inhibited result.
- [ ] The arm delay and the safe separation window are scaled by a configuration factor whose default of
      one shows the truth, so a full fault-and-rearm cycle need not cost thirty seconds of waiting.
- [ ] Both fault classes are selectable from configuration, including a run that exercises both in one log.
- [ ] The reboot a fail-safe needs is the real reboot from the restart ticket, so the link visibly drops.
