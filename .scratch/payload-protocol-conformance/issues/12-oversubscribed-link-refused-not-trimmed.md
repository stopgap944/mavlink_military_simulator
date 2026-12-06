# 12: An over-subscribed link is refused, not silently trimmed

Tracked on GitHub as stopgap944/teensy_mavlink#18, closed here as a mirror.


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
rate-limited STATUSTEXT; the review (fe79a8f) deleted the decorative reserve field; the suspension and
resumption texts are wire evidence since bench-capture-suspend-runC.log (13 claims / 0 failures)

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
- [x] Capture: an over-subscribed schedule answered TEMPORARILY_REJECTED, and a status text visible on the wire
      both halves are wire evidence now. The refusal: .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log
      step 3e answers the 1 ms install "COMMAND_ACK cmd=511 result=1(TEMPORARILY_REJECTED)" (PASS) with the
      already-installed rules still streaming afterwards (step 3f, rule A at 8 copies in 3 s).
      The status texts: .scratch/payload-protocol-conformance/bench-capture-suspend-runC.log (dropper row,
      13 claims checked / 0 failures, 18.79 s). Steps 3a/3b install two 400 ms rules, each
      "COMMAND_ACK cmd=511 result=0(ACCEPTED)", and step 3c shows both streaming inside the budget with no
      capacity text ("fn2=7 fn3=7, 0 capacity STATUSTEXT" — 5.0 fps of the row's 6 fps budget). Step 4a
      installs fn 1 at interval 0 and is "ACCEPTED: the check charges it at its own 0 interval, not at the
      500000 ms default", and the same batch carries "STATUSTEXT sev=4 'payload stream rule suspended'" —
      step 4b pins the pairing: "'payload stream rule suspended' at 9.267 s, install ack 9.267 s". The
      suspended rule then schedules nothing for 3.508 s while the other two keep working (step 5b:
      "dark for 3.508 s: fn1=0 fn2=9 fn3=8 scheduled frame(s)"), the step 5a removal of rule B makes room,
      and "STATUSTEXT sev=6 'payload stream rule resumed'" rides that removal's own ACK ("resumed at
      12.775 s, removal ack 12.775 s"). Step 5b closes it: the resumed rule streams again at the 500 ms
      default ("fn 1 gaps after resume (default stream): [0.501, 0.5, 0.501, 0.501] s, median 0.501 s")
      while fn 2 continues and fn 3, removed, stops ("fn1=5 fn2=7 fn3=0").
      The same log carries the `INVALID_TARGET` refusal on this image too (step 2).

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
- **The capacity pass runs at the end of the same poll that handled the command**, so a suspension caused
  by an install is noticed before that install's answer leaves the device: the `WARNING`(4)
  `payload stream rule suspended` rides the installing command's own `COMMAND_ACK` batch rather than
  arriving on a later tick, and the `INFO`(6) `payload stream rule resumed` rides the removal's own ACK the
  same way (bench-capture-suspend-runC.log step 4b: notice and ack both at 9.267 s; step 5b: both at
  12.775 s). A Client therefore cannot assume the two are separable — it must read the text out of the
  batch it is acking, which is what the capture asserts.
