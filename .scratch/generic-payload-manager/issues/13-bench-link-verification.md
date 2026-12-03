# 13: Bench-link verification

**What to build:** The board layer, which no unit test covers, is accepted by observation: a capture of the
connector is compared against the intended wire surface, including the traffic this device deliberately
does not send, and a reboot is seen to drop and restore the link.

**Blocked by:** 09 (Fault injection), 10 (Firearm and dropper land as data), 11 (Signing behind a
default-off switch), 12 (ESAD off the connector).

**Status:** done — all six boxes closed. Bomb, firearm, dropper and fault (profile 3) images each
flashed and captured on the bench link; the reboot was seen as a 2.82 s link gap with both epochs
moving forward. Evidence: `.scratch/generic-payload-manager/`
`bench-capture-bomb.md`, `bench-capture-bomb-runB.log`, `bench-capture-firearm.md`,
`bench-capture-firearm-runA.log`, `bench-capture-firearm-runB.log`,
`bench-capture-dropper.md`, `bench-capture-dropper-runA.log`,
`bench-capture-fault-runD.log`, `bench_capture.py`, `bench_capture_multiuse.py`,
`bench_capture_firearm2.py`, `bench_capture_fault.py`.

- [x] A captured log of the connector for a bomb run contains exactly the intended message
      set, with no message missing and none unexpected. (Capture A is the full cycle — arm,
      activate, countdown under a rule, arming refused while the window holds; Capture B adds
      `TIMESYNC` and the one-shot pulls. Together the only kinds seen are the ten of §14, all
      with the contract's field values.)
- [x] A capture for a firearm run and for a dropper run confirm the same surface with their own
      Functions and counts. — Both flashed and captured. Firearm (payload id 10): two Function
      records from one wildcard request, one pool of 30 reported under both Functions under the
      same `resource_id`, a full-auto activation spending its burst of five (30→…→3), the last
      burst spending the three units left instead of refusing, then an exhausted pool reported
      with `WRONG_STATE` beside the refusal. Dropper (payload id 12, `activation_pattern`
      `MULTIPLE`, one Function): eight single-item releases down to an exhausted pool, same
      refusal pattern. No ESAD, event, operator-control or control-status frame in either run.
- [x] The deliberately-not-sent list is verified absent: catalogue and component metadata
      exchange, events, operator control and control status, typed profile traffic. (No
      `FILE_TRANSFER_PROTOCOL`, no ESAD frame, no component-metadata, event, operator-control,
      control-status or profile message over the whole capture, including the open-time backlog.)
- [x] A real reboot appears in the capture as a link drop followed by a return, and the instance
      epoch moves forward across the gap. — Captured on the profile-3 fault image: traffic stops,
      the host read fails `Device not configured`, the port enumerates again 2.82 s later, and the
      reports coming back carry `manager_epoch` 8 → 9 and `instance_epoch` 8 → 9 with
      `report_sequence` back to 1. Evidence: `bench-capture-fault-runD.log`.
- [x] A fault run shows the fault expressed across health, availability and an inhibit record on
      the wire, not only in the core's state. — `AVAILABLE`/`NOMINAL` becomes `UNAVAILABLE`/
      `DEGRADED` with `iid=3 state=ACTIVE reason=HEALTH` co-issued under both Functions in the same
      instant, and returns together after the hold. Same log.
- [x] Any gap found is either fixed or written into the contract as a known deviation, with the
      choice recorded in this ticket. — Two gaps found, both written into the contract rather than
      fixed in code, because neither is wrong today:
      (1) the ICD §9 `TIMESYNC` reply named a nonexistent `tc2` field — fixed in the contract, the
      clock is `ts1`;
      (2) a `PAYLOAD_RESOURCE` pull ignores the record selector, so a `resource_id` the Payload
      does not have still answers its pool, while the inhibit and measurement pulls honour it
      (`record=2` answers the link-loss record, a never-raised record answers nothing). Chosen
      deviation, recorded in §6 and §15: every row owns one pool with one `resource_id`, so the
      selector distinguishes nothing until a Payload carries two.
      Two behaviours found on hardware are documented as intended, not deviations: the Safe
      separation window is Payload-level and so refuses arming a *different* Mode while it holds
      (a Mode switch must wait for `CLEAR`), and the fault record is reported with `role=NONE`,
      counting nothing down.
      The process-life counter caveat is recorded in the capture files.
