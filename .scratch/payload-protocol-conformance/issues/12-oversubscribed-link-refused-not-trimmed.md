# 12: An over-subscribed link is refused, not silently trimmed

**What to build:** Asking for more periodic reports than the Bench link can carry is a refusal the Client
hears, not a silent reshuffle it has to discover. The manager works out whether the whole schedule fits
before it says yes; when it does not, the existing rules are left exactly as they were. When capacity falls
later, rules are suspended to make room and the Client is told, in rate-limited text, both when that
happens and when a rule comes back.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Querying and Streaming Reports (budget, reserve and
maximum inventory; the worst-case load computation; suspension order; the rate-limited status text).

**Blocked by:** 11 (Overlapping Stream rules give each record one schedule).

**Status:** ready-for-agent

- [ ] The Bench link path carries a configured periodic budget, a reserve for command, protocol, change-driven and safety-relevant traffic, and a maximum inventory a wildcard can select
- [ ] Before a positive interval is accepted, the worst-case load of the whole schedule is computed against that budget at maximum inventory for wildcards
- [ ] Over budget the answer is TEMPORARILY_REJECTED and every existing rule is left unchanged
- [ ] Nothing is evicted: the oldest entry no longer gives way, so a Client never loses a rule it installed earlier
- [ ] When capacity falls, whole rules are suspended in the documented order — broader wildcards before narrower rules, most recently installed first among equals
- [ ] The Renewal duty draws on the reserve, not the periodic budget, so suspending or removing a rule never stops renewals
- [ ] Suspending a rule and resuming it each emit a status text, rate-limited so a flapping rule cannot flood the link that is already short
- [ ] One-shot replies are answered from the spare the schedule leaves, never from the reserve
- [ ] Mutation check: changing the configured budget changes which intervals are accepted
- [ ] Capture: an over-subscribed schedule answered TEMPORARILY_REJECTED, and a status text visible on the wire
