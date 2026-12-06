# 11: Overlapping Stream rules give each record one schedule

Tracked on GitHub as stopgap944/teensy_mavlink#17, closed here as a mirror.


**What to build:** A Client that installs a wildcard rule and then a narrow rule over the same Function
gets one stream of that record, at the shortest of the intervals that match it — not two copies at two
intervals. Scheduling becomes something the manager resolves per record rather than something each rule
does on its own.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Querying and Streaming Reports ("Where several rules
match one record, the shortest interval wins, and the record has one schedule").

**Blocked by:** None (can start immediately). Gates 12.

**Status:** done — implemented and merged in 6451451; each record rides one schedule at the shortest
matching interval, with rule identity, fallback and report freshness intact; the review (d1f4b43)
stopped a shadowed inhibit/measurement rule burning a report_sequence

- [x] Each matching record is emitted at most once per tick, at the shortest interval among the rules that match it
      — test_stream_rule_resolution.c::test_wildcard_plus_narrow_rule_emits_one_copy_per_record and
      ::test_shorter_rule_installed_later_takes_over_the_schedule; the resolution sits in
      emit_rule_reports, lib/payload_manager/payload_manager.c:2320.
- [x] A wildcard rule plus a single-Function rule no longer emits the same record twice per interval
      — test_wildcard_plus_narrow_rule_emits_one_copy_per_record, and
      ::test_resource_record_resolves_to_one_schedule for the pool record.
- [x] A newly installed rule with a shorter interval takes over the record's schedule
      — test_shorter_rule_installed_later_takes_over_the_schedule.
- [x] Removing that rule falls the record back to the next shortest matching interval rather than to silence
      — test_removing_the_shorter_rule_falls_back_not_silent.
- [x] Rule identity is unchanged: the same message id with the same full selector tuple replaces the rule, whichever Client sent it
      — test_shadowed_rule_keeps_its_identity_for_removal (each rule answers to its exact tuple,
      winner and shadowed alike), on the untouched pre-existing semantics of
      test_payload_manager_intervals.c::test_reinstalling_the_same_rule_replaces_it and
      ::test_different_tuples_are_separate_rules. The key is the tuple alone — no requester field
      exists in the rule table (lib/payload_manager/payload_manager.h:109) — and no test drives a
      second Client replacing the first's rule, so that half is structural, unproven through the seam.
- [x] Minus one still removes only the identical rule and succeeds even when the rule is absent or its target has gone; zero still restores the Payload type's own default
      — test_payload_manager_intervals.c::test_removal_takes_only_the_identical_rule,
      ::test_restoring_the_default_streams_at_the_default_rate and
      test_command_results.c::test_minus_one_accepted_when_rule_and_target_are_gone.
- [x] Every scheduled report is a fresh observation with its own report sequence and observation time
      — test_overlapping_rule_reports_stay_fresh_observations (rising sequence, observation time equal
      to the tick) and, post-review, ::test_shadowed_inhibit_rule_does_not_burn_report_sequence and
      ::test_shadowed_measurement_rule_does_not_burn_report_sequence (a shadowed pass consumes
      nothing, so no gap with no frame behind it).
- [x] Capture: a wildcard rule plus a narrow rule producing one stream on the wire, not two
      — .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log steps 3c/3d: rule A (PAYLOAD_STATE
      fn 2 at 400 ms) measured 13 frames in 5 s alone; after rule B — PAYLOAD_STATE at 400 ms with a wildcard
      Function, overlapping A on fn 2 — is installed, fn 2 still receives 13 copies in 5 s at median gap 0.400 s,
      min 0.399 s. PASS verbatim: "overlapping rules still give fn 2 one copy per interval, not two -> 13 vs 13
      copies, min gap 0.399 s"; copies per Function in the window {1: 13, 2: 13, 3: 20} — the wildcard's extra
      records stream, no record doubles.

## Comments

- **Post-review correction (d1f4b43).** A shadowed inhibit/measurement rule no longer consumes a
  `report_sequence` for a report it did not emit: the two burn-the-sequence tests above are the
  post-review evidence for the freshness box; the state/resource routes already incremented inside
  the emit call and needed no change.
- The renewal collision stays one copy with both rules' schedules advancing
  (test_renewal_under_two_due_rules_stays_one_copy); the evict-the-oldest capacity answer was left,
  as planned, to ticket 12.
