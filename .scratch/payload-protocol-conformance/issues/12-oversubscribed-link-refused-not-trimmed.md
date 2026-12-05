# 12: An over-subscribed link is refused, not silently trimmed

**What to build:** Asking for more periodic reports than the Bench link can carry is a refusal the Client
hears, not a silent reshuffle it has to discover. The manager works out whether the whole schedule fits
before it says yes; when it does not, the existing rules are left exactly as they were. When capacity falls
later, rules are suspended to make room and the Client is told, in rate-limited text, both when that
happens and when a rule comes back.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Querying and Streaming Reports (budget, reserve and
maximum inventory; the worst-case load computation; suspension order; the rate-limited status text).

**Blocked by:** 11 (Overlapping Stream rules give each record one schedule).

**Status:** done — implemented and merged in 384fe22; an over-budget install answers
TEMPORARILY_REJECTED with every existing rule unchanged, whole rules suspend broadest-first with
rate-limited STATUSTEXT; the review (fe79a8f) deleted the decorative reserve field

- [ ] The Bench link path carries a configured periodic budget, a reserve for command, protocol, change-driven and safety-relevant traffic, and a maximum inventory a wildcard can select
      superseded in part — see Comments. The budget and the inventory are configured and proven
      (`bench_link_periodic_budget_fps` / `bench_link_max_wildcard_inventory`,
      lib/payload_manager/payload_manager.h:303-304;
      test_stream_capacity.c::test_wildcard_is_charged_at_max_inventory_not_current_count), but the
      *configured reserve* this box describes was deleted by the review as a number nothing reads;
      the reserve is now structural — what the periodic budget leaves over (ICD
      §3, docs/interface-control-document.md:200).
- [x] Before a positive interval is accepted, the worst-case load of the whole schedule is computed against that budget at maximum inventory for wildcards
      — test_stream_capacity.c::test_wildcard_is_charged_at_max_inventory_not_current_count (charged
      at 4 records, not the two that exist) and ::test_shadowed_rule_is_not_the_thing_that_trips_the_budget.
- [x] Over budget the answer is TEMPORARILY_REJECTED and every existing rule is left unchanged
      — test_over_budget_interval_is_temporarily_rejected_and_rules_unchanged.
- [x] Nothing is evicted: the oldest entry no longer gives way, so a Client never loses a rule it installed earlier
      — test_payload_manager_intervals.c::test_full_rule_table_refuses_the_next_rule_without_eviction;
      the ICD logs the restored reading at §10 (:594-597).
- [x] When capacity falls, whole rules are suspended in the documented order — broader wildcards before narrower rules, most recently installed first among equals
      — test_capacity_drop_suspends_broadest_rule_first and
      ::test_most_recently_installed_suspends_first_among_equals.
- [x] The Renewal duty draws on the reserve, not the periodic budget, so suspending or removing a rule never stops renewals
      — test_renewals_continue_while_a_rule_is_suspended; post-review the exemption is structural
      (renewals are outside the schedule by construction, ICD §3), which is why the deleted field
      changed nothing here.
- [x] Suspending a rule and resuming it each emit a status text, rate-limited so a flapping rule cannot flood the link that is already short
      — test_resume_needs_the_whole_reservation_and_emits_status_text and
      ::test_capacity_status_text_is_rate_limited.
- [x] One-shot replies are answered from the spare the schedule leaves, never from the reserve
      — test_one_shot_pull_is_answered_from_spare_budget_not_the_reserve.
- [x] Mutation check: changing the configured budget changes which intervals are accepted
      — test_changing_the_configured_budget_changes_which_intervals_are_accepted.
- [ ] Capture: an over-subscribed schedule answered TEMPORARILY_REJECTED, and a status text visible on the wire
      half shown, and left open for the other half: .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log
      step 3e answers the 1 ms install "COMMAND_ACK cmd=511 result=1(TEMPORARILY_REJECTED)" (PASS) with the
      already-installed rules still streaming afterwards (step 3f, rule A at 8 copies in 3 s) — the refusal is
      wire evidence now. The status text is not: STATUSTEXT appeared in none of the three post-pass logs
      ("never seen - the schedule never went short of capacity, so no rule was suspended or resumed"), because
      the over-budget case arrived as the documented refusal on the install rather than as a suspension.
      Suspension and resume with their rate-limited texts remain host-suite evidence
      (test_stream_capacity.c::test_resume_needs_the_whole_reservation_and_emits_status_text) until a capture
      pushes a live schedule into suspension.

## Comments

- **Post-review correction (fe79a8f).** The configured reserve field `bench_link_reserve_fps` was
  DELETED as decorative — set in three config rows, read nowhere. The exemption for command, protocol,
  change-driven and renewal traffic is structural (they are outside the periodic schedule by
  construction), and the reserve is what the periodic budget leaves over; the reply window and the
  worst-case inventory stay, and the change was mechanical with no assertion touched. This supersedes
  the configured-reserve half of the first acceptance box, which describes the pre-review answer.
- A suspended rule is charged nothing and a fully shadowed rule adds nothing to the load; the
  wildcard-too-large query refusal (diagram 09) rides the same reply-window arithmetic
  (test_one_shot_pull_is_answered_from_spare_budget_not_the_reserve).
