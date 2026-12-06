# 13: The command results the results table requires

Tracked on GitHub as stopgap944/teensy_mavlink#19, closed here as a mirror.


**What to build:** The manager can say no in the ways the Command Results table says it must. Today it can
only ever answer accepted, unsupported, or the carrier-only result, so a Client that asks for a record that
does not exist is told "accepted" and hears nothing, and a Client that sends a fractional interval is told
"accepted" and gets a wildcard. Both mistakes cost the Client a round trip to discover.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Command Results (the condition-to-result table) and
§ Querying and Streaming Reports (selector parameter values).

**Blocked by:** None (can start immediately).

**Status:** done — implemented and merged in fc49f93 (with f32e600); FAILED names absence, DENIED names
a malformed parameter, and the kept results stay pinned; the review (387b81b, c45ee55) sharpened the
absence boundary and policed the Response target and the query's spares

- [x] A query naming a Payload, Function or record that does not exist is answered FAILED and nothing is sent
      — test_command_results.c::test_query_naming_no_such_payload_is_failed,
      ::test_query_naming_no_such_function_is_failed, ::test_query_naming_never_raised_record_is_failed,
      ::test_query_naming_no_such_measurement_record_is_failed and
      ::test_query_naming_no_such_resource_record_is_failed. The review (387b81b) sharpened the
      boundary this box draws: a record that EXISTS but is not reporting answers ACCEPTED with no
      reports, not FAILED (::test_named_measurement_outside_window_is_accepted_not_failed) — existence
      and currency are different questions.
- [x] A rate other than minus one naming something that does not exist is answered FAILED and changes nothing
      — test_positive_rate_naming_no_such_payload_is_failed and
      ::test_zero_rate_naming_no_such_function_is_failed (also pinned in
      test_payload_manager_intervals.c::test_positive_rate_naming_no_such_payload_is_failed_and_silent).
- [x] A wildcard that matches nothing is still answered ACCEPTED with no reports
      — test_wildcard_query_matching_nothing_is_accepted and
      ::test_wildcard_rate_matching_nothing_is_accepted_and_installs.
- [x] A non-finite or fractional interval or selector is answered DENIED and changes nothing
      — test_fractional_interval_is_denied, ::test_non_finite_interval_is_denied and
      ::test_fractional_selector_is_denied.
- [x] A reserved or out-of-range selector is answered DENIED and changes nothing
      — test_reserved_selector_is_denied and ::test_out_of_range_selector_is_denied.
- [x] An unused parameter left at neither zero nor the permitted NaN is answered DENIED
      — test_unused_parameter_left_dirty_is_denied; the permitted NaN is now read per the selector
      table, per the review (c45ee55): a NaN in a REQUEST_MESSAGE spare is DENIED
      (::test_request_message_nan_in_unused_parameter_is_denied) and a non-zero Response target is
      DENIED (::test_nonzero_response_target_is_denied), with controls so nothing over-denies. This
      supersedes the box's pre-review reading, in which every unused position read zero-or-NaN alike
      and the Response target went unchecked entirely.
- [x] A parameter left at NaN is still read as the wildcard
      — test_nan_parameters_are_still_the_wildcard and, in the intervals suite,
      test_nan_unused_selector_reads_as_wildcard; SET_MESSAGE_INTERVAL's own spare keeps its
      zero-or-NaN reading (a c45ee55 control).
- [x] Minus one with valid selectors stays ACCEPTED even when the rule and its target are both gone
      — test_minus_one_accepted_when_rule_and_target_are_gone (the same test holds the post-review
      contrast that a positive rate on the absent id 9 still answers FAILED).
- [x] The unsupported result and the carrier-only result keep their current meaning
      — test_unsupported_and_carrier_only_keep_their_meaning, alongside the untouched
      test_payload_manager_intervals.c::test_unrecognised_command_is_answered_unsupported and
      ::test_integer_carrier_is_answered_long_only.
- [x] Capture: a query for a never-raised record answered FAILED, and a fractional interval answered DENIED, as a Client reads them
      — .scratch/payload-protocol-conformance/bench-capture-bomb-surface-runB2.log steps 3a/3b/3c, read by the
      bench Client (sys 1 comp 0): REQUEST_MESSAGE PAYLOAD_STATE naming fn 99 and PAYLOAD_INHIBIT naming record 7
      both answer "COMMAND_ACK cmd=512 result=4(FAILED)" with nothing sent beside them (PASSes), and
      SET_MESSAGE_INTERVAL PAYLOAD_STATE at 100000.5 us answers "COMMAND_ACK cmd=511 result=2(DENIED)" scheduling
      nothing (step 3d: "0 state frame(s) in 1.5 s"). Worth the note: the first attempt's 3a/3b read DENIED because
      the harness itself packed NaN into parameter 5 — bench-capture-bomb-surface-runB.log — the device answering
      the malformed query per the table, exactly as this ticket's sixth box and c45ee55 pin it.

## Comments

- **Post-review corrections (387b81b, c45ee55).** 387b81b separates record existence from currency —
  FAILED is reserved for what does not exist, and the safe-separation countdown named outside its
  window is ACCEPTED with nothing sent — which refines the first box rather than undoing it. c45ee55
  polices the Response target (parameter 7 must be zero on both commands) and the query's spare
  parameters 5/6 (zero only; the table grants NaN just to SET_MESSAGE_INTERVAL's spare 6) against the
  selector table; the Response-target DENIED is a new answer the ticket's boxes never named, and it
  supersedes the pre-review uniform unused-parameter reading in the sixth box.
- The catalogue status keeps parameters 4 and 5 as its correlation key, so parameter 5 escapes the
  selector and unused-parameter checks for that command alone.
