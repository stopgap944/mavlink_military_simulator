# 03: The epoch probe is refused, not completed

Tracked on GitHub as stopgap944/teensy_mavlink#9, closed here as a mirror.


**What to build:** When a Client sends the probe — an operation request with the no-operation operation —
to find out which Instance it is talking to, the answer is the refusal the Processing Order promises, not a
successful completion. The probe changes nothing and completes nothing; it exists so its status can name
the current Instance epoch.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Processing Order step 6, § Instance Changes.

**Blocked by:** None (can start immediately).

**Status:** done — implemented and merged in 7ab2298; the probe answers REJECTED + UNSUPPORTED under
its own key naming the live epoch, changes nothing, and the post-pass harness expects the refusal

- [x] A request carrying the no-operation operation is answered with stage REJECTED and result UNSUPPORTED
      — test_epoch_probe_refused.c::test_probe_is_refused_unsupported_with_the_current_epoch; the old
      COMPLETED + SUCCESS pin was retargeted in test_per_function_arming.c and test_fault_injection.c.
- [x] The refusal carries the current Instance epoch so the Client can still adopt it
      — same test asserts `current_instance_epoch == LIVE_EPOCH` beside the echoed
      `requested_instance_epoch` (mutation-checked on the persisted epoch), and
      bench_capture_bomb_pc.py::probe_epoch adopts that field as the epoch every later request names.
- [x] The probe changes nothing: no state change, no Unit spent, no Inhibit record touched
      — test_probe_changes_nothing (magazine count and ladder position unmoved) and
      test_probe_opens_no_window_and_moves_no_state (the Safe separation window still refuses an arm
      afterwards).
- [x] The refusal is answered under the request's own status key, so the Client can match it
      — same first test asserts request_id, session_id and both requester ids echo the probe;
      test_repeated_probe_answers_the_recorded_refusal and
      test_probe_under_a_new_key_is_a_fresh_refusal cover the record path and a fresh key.
- [x] The bench harness reads the refusal as the expected probe answer instead of a success
      — bench_capture_bomb_pc.py::probe_epoch (`.scratch/payload-protocol-conformance/`), whose first
      claim is `probe answered REJECTED / UNSUPPORTED`, and the same step in
      bench_capture_dropper_pc.py; the pre-pass harness records the old COMPLETED/SUCCESS answer it
      replaces (bench-capture-conformance.md §1).
- [x] Capture: the probe answered REJECTED with UNSUPPORTED on the wire
      — .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log step 1: the operation=NONE probe
      answers "op=NONE stage=REJECTED result=UNSUPPORTED ... curep=2" (PASS), the refusal names the current epoch
      for adoption (PASS "requested 0, current 2"), and the probe ran nothing (PASS "no state, resource or inhibit
      beside the refusal -> 0 state / 0 resource / 0 inhibit"). Re-confirmed on the bomb row:
      bench-capture-bomb-surface-runB2.log step 1 (curep=4) and bench-capture-bomb-cancel-runB.log step 1 (curep=3).

## Comments

- The probe stays outside every gate: a Fail-safe answers it the same refusal
  (test_fault_injection.c::test_probe_is_unaffected_by_a_fail_safe), and step 6 keeps it out of the
  step-8 staleness check (test_stale_instance_refused.c::test_probe_with_epoch_zero_is_unsupported_not_stale).
