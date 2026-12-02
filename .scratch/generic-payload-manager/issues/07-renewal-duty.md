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
