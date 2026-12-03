# 07: Renewal duty

**What to build:** An armed payload keeps refreshing itself so a client never shows a stale state, and a
payload that has just changed state keeps refreshing the new state long enough for a client that was
briefly out of step to catch it.

**Blocked by:** 04 (Per-Function arming).

**Status:** done — implemented and merged in 8dc69f1; half-validity renewal cadence and the inclusive three-period tail, both pinned to the injected clock

- [x] A Function in arming, armed, activating, active or deactivating renews its state report at no more
      than half the validity period it last reported.
      — test_payload_manager_renewal.c::test_armed_function_renews_at_half_the_validity_period (500 ms
      against the 1000 ms the report carries, nothing at 499 ms); live-state set in
      activation_state_is_live, src/payload_manager.c:415; on the wire, firearm run A
      "[  6.074] PAYLOAD_STATE                fn=1 ep=1 seq=2 act=ARMED" half a second after seq=1 at
      5.573 against valid_for_msec 1000. Arming, activating, active and deactivating are covered by the
      predicate but still unproven through the seam.
- [x] Renewals come from the safety reserve and are independent of any stream rule the client installed.
      — test_payload_manager_renewal.c::test_renewal_is_independent_of_the_stream_rule_table renews with
      a rule naming only the other Function and keeps renewing once that rule is removed;
      test_renewal_and_scheduled_report_collide_into_one_copy lets the renewal win the slot and the due
      rule take the same copy.
- [x] A Function that leaves those conditions keeps renewing its new state for at least three validity
      periods, then goes quiet.
      — test_payload_manager_renewal.c::test_leaving_live_state_renews_new_state_for_three_periods, last
      renewal at exactly 3 × valid_for then quiet;
      ::test_rearming_during_the_tail_keeps_renewing for re-entry inside the tail.
- [x] Unsolicited intervals default to zero, so startup, change and renewal are the only unsolicited
      traffic by default.
      — test_payload_manager_renewal.c::test_disarmed_at_boot_stays_quiet emits heartbeat only across
      6 s of ticks (PM_HEARTBEAT_INTERVAL_USEC, src/payload_manager.h:32);
      test_payload_manager_intervals.c::test_restoring_the_default_silences_an_unsolicited_report; all
      three payload tables leave default_interval_usec zero.
- [x] A per-type default interval field is retained in the configuration table so a default stream is a
      data change rather than new logic.
      — pm_config.default_interval_usec, src/payload_manager.h:188, resolved at emit time in
      src/payload_manager.c:1378;
      test_payload_manager_renewal.c::test_default_interval_field_streams_as_a_data_change streams a
      never-live Function at a test-local 300 ms default, with no code change.
- [x] A renewal carries the same report content as a change-driven report, not a reduced form.
      — test_payload_manager_renewal.c::test_renewal_carries_full_change_report_content compares every
      field of the renewal with the arm's change report on the self-activating proximity Function,
      whose self_activation a reduced form would have dropped.
- [x] Renewal timing is driven by the injected clock, so the suite proves the half-validity cadence and
      the three-period tail without waiting in real time.
      — now_usec is the only clock the core reads, through payload_manager_tick();
      test_armed_function_renews_at_half_the_validity_period and
      test_leaving_live_state_renews_new_state_for_three_periods step it in 500 ms increments and the
      whole suite runs in 0.15 s with no wait in it.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on
by later tickets:

- **Renewal-versus-scheduled collision — settled.** The renewal takes precedence: it emits the state
  report for this tick, and a due `PAYLOAD_STATE` rule naming that Function takes the same copy as its
  scheduled observation instead of sending an identical second one. The rule's schedule still advances to
  this tick, so a collision never shifts the rule's rhythm. One report on the wire, both duties met. The
  renewal wins the slot because the safety duty must not be skipped for a client's schedule; the report is
  a fresh observation either way, so one copy answers both. Proven by a test whose rule interval equals
  the half-validity cadence, so every renewal tick collides.
- **Cadence and tail anchor.** The renewal interval is half the `valid_for_msec` the Function's own report
  carries — the same datum the client ages the report against. Every change-driven report re-anchors the
  duty at the moment of the change. The tail deadline is inclusive: after leaving the live condition the
  last renewal lands at exactly three validity periods past the change, then the Function goes quiet.
- **The tail applies only to a Function that was live.** A Function disarmed since boot has no renewal
  duty at all, so a disarmed payload emits nothing unsolicited beyond the heartbeat.
- **Live states exercised.** Reachable now: DISARMED→ARMED (cadence, independence, full content) and
  ARMED→DISARMED (tail, quiet, re-arm inside the tail). Not reachable until the activation ticket adds the
  activation run: arming, activating, active, deactivating. `activation_state_is_live` already covers all
  five per the spec's list, so reaching them needs no renewal change; they are untested through the seam
  until then.
- **Default stream stays data.** The bomb table's `default_interval_usec` stays all zero, so startup,
  change and renewal are the only unsolicited traffic by default. The non-zero default path is proven by
  a test-local configuration rather than by changing the bomb table, matching ticket 03.
