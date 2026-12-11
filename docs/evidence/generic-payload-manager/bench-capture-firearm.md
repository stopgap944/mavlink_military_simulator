# Bench capture — firearm run (ticket 13)

Evidence for ticket 13, box 2. The firearm is the first multiple-use type on the
bench, and the only one with two Modes drawing on a single pool.

- Device: Teensy 4.0, system id 2, component id 190, `/dev/cu.usbmodem21213101`.
- Build: integration branch tip `a0f3149` (after the refactor round), payload type
  `PGM_PAYLOAD_FIREARM`, fault profile off, signing off, `bench_time_scale` 1.0.
- Row under test: payload id 10, one pool (`resource_id` 1) of capacity 30 shared by
  Function 1 "semi-auto" (`burst_size` 1) and Function 2 "full-auto"
  (`burst_size` 5), safe separation window 5 s, `valid_for_msec` 1000 on each Function.
- Method: `docs/evidence/generic-payload-manager/bench_capture_multiuse.py` and
  `bench_capture_firearm2.py`, same harness as the bomb run — standard library only,
  frames hand-parsed and CRC-validated, backlog burst drained before any rate is read.

## Run A — `bench-capture-firearm-runA.log`

Enumeration and the first spend, and the discovery recorded under Findings.

| Observation | Evidence |
| --- | --- |
| Wildcard info request returns one record per Mode | 2 × `PAYLOAD_INFO` |
| One pool, reported under both Modes, deduplicable on `resource_id` | `fn=1 res=1 rem=30 cap=30` and `fn=2 res=1 rem=30 cap=30` at the same instant |
| Semi-auto activation spends exactly one unit | `rem=30` → `rem=29` on one `ACTIVATE` |
| A multiple-use Function returns to ARMED after a spend, not COMPLETED | `act=ACTIVATING` then `act=ARMED` in the same activation |
| Renewal cadence is half the reported validity | `PAYLOAD_STATE` for fn=1 at 0.5 s intervals against `valid_for_msec` 1000 |

## Run B — `bench-capture-firearm-runB.log`

The magazine drained through full-auto, which is what exercises the shared pool.

| Observation | Evidence |
| --- | --- |
| One activation spends the whole burst of 5 | `rem` 28 → 23 → 18 → 13 → 8 → 3 across six activations |
| The last burst spends what is left rather than refusing or going negative | from `rem=3`, one activation reports `rem=0` with `state=EXHAUSTED`, stage COMPLETED result SUCCESS |
| Exhaustion is reported, not inferred | `PAYLOAD_RESOURCE ... rem=0 cap=30 state=EXHAUSTED` |
| Activation on a spent Function is refused, and the exhausted pool is reported beside the refusal | `ACTIVATE` → `REJECTED / WRONG_STATE`, with `state=EXHAUSTED` in the same window |
| Disarm still works after exhaustion | `DISARM` → `COMPLETED / SUCCESS` |
| Message set over the run | HEARTBEAT, PAYLOAD_STATE, PAYLOAD_RESOURCE, PAYLOAD_INHIBIT, PAYLOAD_OPERATION_STATUS, PAYLOAD_INFO, PAYLOAD_CATALOGUE_STATUS, COMMAND_ACK; no ESAD frame, no event, no control-status frame |

## Findings

1. **The safe separation lockout is payload-wide, and it gates arming but not firing.**
   Run A armed Function 2 while the window raised by Function 1's activation still held,
   and the device answered `ARM` with `REJECTED / INHIBITED`; the record
   `iid=1 reason=LOCKOUT` was reported ACTIVE under *both* Functions. Every later
   activation of that never-armed Mode was then refused `WRONG_STATE`. Run B waited for
   the record to report `CLEAR` before arming, and everything after that succeeded.
   Consequences a client must know: arming either Mode is refused for the length of the
   window after any activation, so a Mode switch mid-session has to wait for `CLEAR`;
   and repeated activations are *not* blocked by a held window, which is what makes
   fire-to-fire cycling work. Recorded here for the contract, §inhibit semantics.
2. **A stale backlog makes the first read of a session misleading**, as the bomb run
   found; Run A's drain window carried 17 heartbeats and 2 inhibit records in one burst, and the bomb
   runs drained larger ones (39 and 45 heartbeats), the ring buffer being about forty-five frames
   deep — some forty-five seconds of backlog at 1 Hz.
   Both harnesses discard it before measuring.
3. **The pool is process-scoped, so a run does not start at full capacity.** Run B began
   at `rem=28` because Run A had already spent units and this build has no path to a
   reboot with faults off. A client must read the pool rather than assume capacity.
