# 04: Per-Function arming

**What to build:** Arming belongs to a Function, not to the payload. An operator arms command-detonate and
proximity stays disarmed, and moving the operator's selection between Modes sends nothing at all to the
payload. Requests are answered the way the protocol defines, with duplicates suppressed so a resend on a
lossy link cannot double-answer.

**Blocked by:** 02 (Payload manager seam and the enumeration tracer).

**Status:** done — implemented and merged in 5c27b56; per-Function arm and disarm over the operation exchange

- [x] An arm addressed to one Function changes only that Function; the other Function's state report is
      unchanged.
      — test_per_function_arming.c::test_arm_changes_only_the_addressed_function
- [x] Each Function reports its own position on the activation ladder; there is no payload-level or
      mirrored arming state.
      — test_per_function_arming.c::test_each_function_reports_its_own_ladder_position
- [x] Changing which Function an operator input drives produces no outbound message.
      — test_per_function_arming.c::test_selecting_a_different_function_emits_nothing
- [x] An activation attempted against a disarmed Function is refused with a wrong-state result.
      — test_per_function_arming.c::test_activate_while_disarmed_is_wrong_state; firearm capture
      "op=ACTIVATE stage=REJECTED result=WRONG_STATE fn=2" with fn 2 never armed
- [x] A repeated request carrying the same requester, session and request key is answered as a duplicate
      and does not re-run the operation.
      — test_per_function_arming.c::test_duplicate_request_is_answered_as_duplicate
- [x] An arm that is already satisfied, arriving under a fresh request key, is accepted rather than
      reported as a duplicate.
      — test_per_function_arming.c::test_already_satisfied_arm_under_fresh_key_is_accepted
- [x] A cancellation is accepted and answered.
      — test_per_function_arming.c::test_cancellation_is_answered
- [x] Operation requests are answered with operation status echoing the correlation keys, never with a
      command acknowledgement.
      — test_per_function_arming.c::test_operation_status_echoes_correlation_keys
- [x] A generic operation the addressed Function does not advertise is answered unsupported.
      — test_per_function_arming.c::test_unadvertised_operation_is_unsupported
- [x] Where the two Functions are in different states, the heartbeat mirror follows a documented rule,
      and that rule is written into the contract so a viewer is not guessing.
      — test_per_function_arming.c::test_heartbeat_mirror_follows_most_advanced_function and
      test_heartbeat_mirror_orders_on_ladder_not_codeword; rule in the contract §2 mirror rule;
      bomb capture "the heartbeat mirror rule §2 on the wire"
