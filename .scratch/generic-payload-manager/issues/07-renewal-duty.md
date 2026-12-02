# 07: Renewal duty

**What to build:** An armed payload keeps refreshing itself so a client never shows a stale state, and a
payload that has just changed state keeps refreshing the new state long enough for a client that was
briefly out of step to catch it.

**Blocked by:** 04 (Per-Function arming).

**Status:** ready-for-agent

- [ ] A Function in arming, armed, activating, active or deactivating renews its state report at no more
      than half the validity period it last reported.
- [ ] Renewals come from the safety reserve and are independent of any stream rule the client installed.
- [ ] A Function that leaves those conditions keeps renewing its new state for at least three validity
      periods, then goes quiet.
- [ ] Unsolicited intervals default to zero, so startup, change and renewal are the only unsolicited
      traffic by default.
- [ ] A per-type default interval field is retained in the configuration table so a default stream is a
      data change rather than new logic.
- [ ] A renewal carries the same report content as a change-driven report, not a reduced form.
- [ ] Renewal timing is driven by the injected clock, so the suite proves the half-validity cadence and
      the three-period tail without waiting in real time.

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
