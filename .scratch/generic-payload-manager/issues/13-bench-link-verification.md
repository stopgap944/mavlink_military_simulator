# 13: Bench-link verification

**What to build:** The board layer, which no unit test covers, is accepted by observation: a capture of the
connector is compared against the intended wire surface, including the traffic this device deliberately
does not send, and a reboot is seen to drop and restore the link.

**Blocked by:** 09 (Fault injection), 10 (Firearm and dropper land as data), 11 (Signing behind a
default-off switch), 12 (ESAD off the connector).

**Status:** in-review — bomb, firearm and dropper runs captured; only the reboot and fault
runs remain, both needing the fault build. Evidence: `.scratch/generic-payload-manager/`
`bench-capture-bomb.md`, `bench-capture-bomb-runB.log`, `bench-capture-firearm.md`,
`bench-capture-firearm-runA.log`, `bench-capture-firearm-runB.log`,
`bench-capture-dropper-runA.log`, `bench_capture.py`, `bench_capture_multiuse.py`,
`bench_capture_firearm2.py`.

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
- [ ] A real reboot appears in the capture as a link drop followed by a return, and the instance
      epoch moves forward across the gap. — With faults off nothing triggers `sys_reboot`; no
      reboot occurred (device clock rose monotonically, both epochs stayed 1). Needs the fault
      (Fail-safe) build.
- [ ] A fault run shows the fault expressed across health, availability and an inhibit record on
      the wire, not only in the core's state. — Fault profile is off in this build; needs the
      fault build to put a fault on the wire.
- [x] Any gap found is either fixed or written into the contract as a known deviation, with the
      choice recorded in this ticket. — No code deviation was forced; the one finding (the ICD §9
      `TIMESYNC` reply names a nonexistent `tc2` field) was fixed in the contract, and the
      process-life counter caveat is recorded in the capture file.
