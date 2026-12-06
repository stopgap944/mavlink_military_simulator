# 06: Activations take real time, and the stages show it

Tracked on GitHub as stopgap944/teensy_mavlink#12, closed here as a mirror.


**What to build:** An Activation occupies a configured interval instead of finishing on the next scheduler
tick, so a Client can see it granted, running, and finished as three moments rather than one. This is the
prefactor the cancellation, continuous-operation and fault-ending tickets all need: without an interval
there is nowhere for those behaviours to happen. A Function that wants the old behaviour configures a zero
duration and keeps it.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (activation-pattern table; the stage and
result pairs a receiver will not discard).

**Blocked by:** None (can start immediately). Gates 07, 08, 09 and 14.

**Status:** done — implemented and merged in 71af7c4; Activations occupy a per-Row duration scaled by
`bench_time_scale`, opening ACCEPTED → EXECUTING → COMPLETED with the Unit spent at the grant

- [x] Each Function carries an Activation duration in the payload table, scaled by the same bench knob that already compresses the Safe separation timer, so a capture can run compressed or at full speed
      — `activation_duration_usec` on the Function row, lib/payload_manager/payload_manager.h:171,
      scaled by `pm_config.bench_time_scale` (:155) in pm_scaled_duration_usec;
      test_activation_duration.c::test_activation_duration_is_scaled_by_the_bench_knob (20 s device
      truth at scale 1/10 closes 2 s after the grant, not 20).
- [x] A granted generic operation reports ACCEPTED at the grant, EXECUTING while it runs, and COMPLETED with SUCCESS at the end of the interval
      — test_granted_activation_reports_accepted_executing_completed.
- [x] Only stage-and-result pairs the dialect declares valid are emitted; the refusal is never reported under a key for which ACCEPTED or EXECUTING has already been reported
      — test_only_dialect_valid_stage_result_pairs_are_emitted;
      test_stop_inside_the_interval_preempts_the_run holds the pre-emption pair inside the interval.
- [x] The Unit is spent at the start of the interval and the resource report shows the reduced count before the completion status arrives
      — test_unit_is_spent_at_grant_before_completion_arrives (the reduced count rides the ACCEPTED
      batch, the completion is a later tick).
- [x] The Function stays ACTIVATING for the interval and reaches its pattern's post-Activation state only at the end
      — test_function_stays_activating_until_the_interval_ends.
- [x] A duration of zero preserves the current next-tick behaviour for rows that want it
      — test_zero_duration_preserves_next_tick_completion.
- [x] The emit batch capacity is raised to carry a grant, a state report, a resource report and an acknowledgement for one request, and stays documented as a capacity
      — PM_MAX_EMIT 24 (raised from 16), lib/payload_manager/payload_manager.h:32, commented
      "A capacity, not a contract: a bigger table can raise it further".
- [x] Mutation check: changing the configured duration changes the tested expectation, so the test proves the number
      — test_the_completion_reads_the_duration_on_its_own_row: the expectation is computed from the
      row's number, so moving the configured duration moves the test and does not merely re-pass.
- [x] Capture: the grant-to-completion interval visible on the wire with timestamps
      — .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log step 5c: ACCEPTED at [35.054],
      EXECUTING at [35.155], COMPLETED/SUCCESS at [37.056] for req=65877441, and the claim PASSes measured —
      "grant-to-completion matches the row's activation_duration_usec (2.0 s) -> device clock 2.002 s, host
      arrival 2.002 s (100 ms device tick)". The zero-duration release shows the EXECUTING-at-grant shape (4b)
      and the grapple's two 0.801 s runs (6.1/6.2) the row's other number, 750 ms plus a tick.

## Comments

- ACCEPTED is reported as permitted latitude, never mandated (ICD §10); the zero-duration rows keep
  EXECUTING-at-grant, so a Client must not wait for ACCEPTED (ICD §15).
- This ticket is the prefactor 07, 08, 09 and 14 all build on; the completion site is now
  end_run_record / pm_advance_activations, lib/payload_manager/payload_manager.c:3546 after the
  review's refactor (e29f34b).
