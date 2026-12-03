# 09: Fault injection

**What to build:** The simulated payload misbehaves on a seeded timer so a surprising bench run can be
replayed exactly, in two classes: a fault that clears itself, and a fail-safe that holds until the payload
is restarted. A bench run can watch a client recover from one and fail again inside a single log.

**Blocked by:** 06 (Safe separation inhibit and its countdown), 08 (Epochs, persistence and restart).

**Status:** done — implemented and merged in 40e06df; seeded faults in two classes, a held fail-safe, and a configured arm-delay scale

- [x] Faults are triggered from a seeded source, so the same seed reproduces the same run.
- [x] A self-clearing fault expires on a timer and the payload returns to service on its own.
- [x] A fail-safe holds until restart and refuses operations while it holds.
- [x] A fault is expressed across the state axes together: health, availability, and an inhibit record.
- [x] An operation refused because of a fault names an inhibited result.
- [x] The arm delay and the safe separation window are scaled by a configuration factor whose default of
      one shows the truth, so a full fault-and-rearm cycle need not cost thirty seconds of waiting.
- [x] Both fault classes are selectable from configuration, including a run that exercises both in one log.
- [x] The reboot a fail-safe needs is the real reboot from the restart ticket, so the link visibly drops.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on
by later tickets:

- **The seed is the whole random source, and the core owns the generator.** `pm_config.fault_seed` seeds an
  xorshift32 the core steps itself; the core calls no `rand()` and reads no clock, so the same seed, the
  same injected clock sequence and the same inbound traffic emit the same messages. Proven by replay: one
  scripted session (40 ticks, stream rules, operations, both `payload_manager_report_link` edges) captured
  message-for-message — 83 emitted messages, identical between two runs of one seed, and a one-bit seed
  change lands the first fault at a different instant. Proven non-vacuous: the log holds a fault landing and
  a fault clearing.
- **Replayability is equality of message kind and payload, not of the whole frame.** The library counts
  packet sequence numbers per channel for the life of the process, so `seq` keeps running across a restart
  and records where a frame sat in the log rather than what the manager decided. **Ticket 13's bench-log
  capture must not compare `seq` across replays.**
- **The timer arms on the first tick and re-arms at every restart**, each Instance drawing its own sequence
  from the configured seed, so a replay never depends on how many strikes an earlier Instance made. `init`
  takes no clock, which is why the strike is a delay from the first reading rather than an absolute instant.
  A seed of 0 gets a fixed nonzero start, because xorshift cannot step out of 0. The gap is drawn uniformly
  from the closed `[fault_gap_min_usec, fault_gap_max_usec]` range; `max == min` is a fixed delay.
- **The fault is the third inhibit record**: `PM_INHIBIT_ID_FAULT` = 3 with reason HEALTH(2) and no linked
  measurement. A self-clearing fault reports `inhibit_state` ACTIVE(51); a Fail-safe reports FAULT(60), the
  dialect's own way of telling a client this one holds until restart rather than counting down. Currency is
  by change and by rule exactly as the other two records (ticket 06): landing and clearing emit a report of
  their own, a one-shot pull answers it by record id, and an installed `PAYLOAD_INHIBIT` rule keeps it fresh.
  The pull and rule paths now share one `emit_raised_inhibit_reports` for all three records. Contract must
  name id 3.
- **Health and availability were not wired before this ticket** — `PAYLOAD_STATE` reported NOMINAL and
  AVAILABLE as constants. They now read the fault: DEGRADED while a self-clearing fault holds, FAULT while a
  Fail-safe holds, NOMINAL in service; UNAVAILABLE throughout either, AVAILABLE otherwise. Nothing else moves
  them, and the arm-delay and link-loss records still leave both axes untouched. A fault does not touch
  `activation_state`: a Fail-safe refuses operations rather than reporting a lifecycle state of its own.
- **A fault refuses every generic operation, not only arming** — arm, disarm, activate, deactivate, reset
  and self-test all answer REJECTED + `PAYLOAD_OPERATION_RESULT_INHIBITED` with the fault's record filed
  beside the answer under the requested Function. RESET is refused on purpose: a Fail-safe that would accept
  a reset could be commanded back into action, which is the thing story 41 forbids. The gate sits after the
  capability check and before both the arm-inhibit gate and the activation precondition, so a fault reads
  INHIBITED rather than WRONG_STATE. The probe (operation NONE) is unchanged.
- **The scaling factor is `pm_config.bench_time_scale`, a float with 1.0 showing the truth**; the bomb table
  carries 1.0 and a table that never set the field (0.0) is read as 1.0 rather than as "no wait at all". It
  scales `safe_separation_duration_usec` — this device's arm delay — so the same 30 s window leaves the seam
  as 0.9375 s at a 1/32 factor, with the guard rail intact (held through the end instant, closed one tick
  later). The fault timer's own gap and hold are bench data configured outright and are **not** scaled.
  Ticket 06 offered scaling the field itself instead; the factor is core logic now, so a payload table stays
  at the truth and a bench run changes one field. Proven end to end: fault, self-clear, arm, Activation, then
  the other Mode's arm refused to the scaled end instant and taken one tick later — a full fault-and-rearm
  cycle in under a second of injected clock where the device would wait thirty.
- **The Fail-safe asks for the reboot; the board performs it.** `payload_manager_needs_restart(pm)` is true
  from the moment a Fail-safe lands until any restart clears it; the board's poll checks it after
  transmitting, so the record and state reports reach the log before the link drops. Both restart modes
  clear it, and the instance-only one resets the fault record to never-raised with the rest of the Instance's
  records. **`CONFIG_REBOOT=y` had to be added to `prj.conf`**: this Zephyr compiles `sys_reboot()` out by
  default, so teensy40 did not link once the call was referenced (the build note's "no extra Kconfig
  required" held only while `board_restart` was unreferenced and gc-sectioned).
- **The board selects the fault configuration through Kconfig**: `PGM_FAULT_PROFILE` (0 off, 1 self-clearing,
  2 Fail-safe, 3 both in one log — mirroring `enum pm_fault_profile`), `PGM_FAULT_SEED`, and
  `PGM_ARM_DELAY_SCALE_PERCENT` (100 = truth). All default to no faults and the truth, so the bomb boots
  faultless and a drone image is unchanged. The bomb table carries the fault row as data (5–20 s gap,
  5 s self-clear hold) for a bench run to switch on.
- **The fault pass runs before the reporting passes** and its state reports count in the collision mask, so a
  due `PAYLOAD_STATE` rule takes the fault's change copy as its scheduled observation — ticket 07's one-report
  rule holds with a third kind of change added.
- **Only hardware can prove the last criterion's visible drop.** Through the seam the Fail-safe demands the
  real reboot and a re-initialised core comes back nominal with the manager epoch moved on; the USB bench link
  dropping and the host re-enumerating are ticket 13's bench-log acceptance.
- `PM_MAX_EMIT` 16 still covers the worst tick: three records filed under two Functions, two renewals, the
  measurement and the heartbeat.

