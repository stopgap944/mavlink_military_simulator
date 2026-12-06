# 02: A resend returns the recorded status

Tracked on GitHub as stopgap944/teensy_mavlink#8, closed here as a mirror.


**What to build:** A Client that lost an Activation's final status resends the request and finds out what
happened. Instead of a flat duplicate acknowledgement it receives the status the manager recorded — the
final stage and result for a finished request, the current stage for one still running — carrying the time
the manager originally produced it. This is the one case the resend mechanism exists for, and today it is
the one case answered wrongly.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Repeated Requests and Records, § Operations.

**Blocked by:** None (can start immediately).

**Status:** done — implemented and merged in 92bda3a; a resend replays the recorded stage, result and
production time, and the compared field set was completed after review in 040b338

- [x] A granted and finished request, resent under the same key, is answered with the recorded final stage and result rather than the duplicate pair
      — test_resend_recorded_status.c::test_finished_resend_returns_recorded_outcome (COMPLETED +
      SUCCESS under the original key, and explicitly not UNKNOWN + DUPLICATE).
- [x] The replay carries the recorded result time; a replay of a request for which no status has been sent yet carries the replay time
      — test_replay_carries_recorded_result_time (result_time_usec is the 2200000 production tick, not
      the 5000000 replay stamp; mutation-checked by moving the completion tick). The no-status-sent
      half is not reachable as a separate inbound frame through this synchronous seam — every recorded
      request answers within its own handling — so that branch is retained for faithfulness and is
      unproven through the seam, per the test's own comment.
- [x] A repeat of a request that is still running answers its current stage
      — test_running_resend_answers_current_stage (EXECUTING + UNKNOWN before the completion tick, and
      the in-flight run still completes afterwards).
- [x] A repeat whose outcome is no longer held is answered with the unknown stage and the duplicate result
      — test_repeat_of_released_outcome_is_unknown_duplicate (the key survives in the released-key list
      after the record set rounds over; UNKNOWN + DUPLICATE, not a re-run).
- [x] A repeat that differs from the record in a field other than the key is answered with the unknown stage and the duplicate result
      — test_repeat_differing_in_a_field_is_unknown_duplicate and, post-review (040b338),
      test_repeat_with_different_instance_epoch_is_unknown_duplicate,
      test_repeat_with_different_valid_for_msec_is_unknown_duplicate,
      test_repeat_with_different_input_is_unknown_duplicate and
      test_repeat_with_different_input_len_is_unknown_duplicate; the comparison is
      request_matches_record, lib/payload_manager/payload_manager.c:2822.
- [x] A repeat neither re-executes the operation nor re-runs its checks: no second Unit spent, no second Safe separation window opened
      — test_repeat_does_not_respend_or_reopen_window.
- [x] The operation-record capacity is raised to hold outcomes for a resending link, and stays documented as a capacity rather than contract
      — PM_MAX_OPERATION_RECORDS 16 (raised from 4), lib/payload_manager/payload_manager.h:43,
      commented "capacity, not a protocol contract (Repeated Requests and Records)".
- [x] Capture: a resend after the final status is answered with the recorded status on the wire
      — .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log steps 4c/4d: the Client lets the final
      COMPLETED of ACTIVATE req=65877439 go uncollected for 1.5 s, then sends the identical request. Exactly one
      status frame answers — "op=ACTIVATE stage=COMPLETED result=SUCCESS ... req=65877439" (PASS: "exactly one,
      COMPLETED / SUCCESS") — carrying the RECORDED time: PASS "recorded 465922000 us, replay 465922000 us", and
      no duplicate pair (PASS: "no EXECUTING and no pool report on the repeat", 0 resource frames).

## Comments

- **Post-review correction (040b338).** The record match now compares `instance_epoch`,
  `valid_for_msec` and the `input` (over its first `input_len` bytes) alongside the selector fields,
  and deliberately excludes `request_time_usec` and `time_basis` so a Client may re-stamp a resend —
  a literal field-for-field match would stop an identical resend recovering its lost final status.
  The four `test_repeat_with_different_*_is_unknown_duplicate` cases drive each omitted field past
  the match with an identical-resend control beside each.
- A descriptor difference on a `PROFILE` request stays its own answer
  (test_repeat_with_descriptor_difference_is_profile_mismatch), and generic operations record an
  empty output — no canonical-JSON buffer was added.
