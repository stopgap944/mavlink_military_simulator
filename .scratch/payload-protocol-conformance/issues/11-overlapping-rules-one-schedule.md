# 11: Overlapping Stream rules give each record one schedule

**What to build:** A Client that installs a wildcard rule and then a narrow rule over the same Function
gets one stream of that record, at the shortest of the intervals that match it — not two copies at two
intervals. Scheduling becomes something the manager resolves per record rather than something each rule
does on its own.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Querying and Streaming Reports ("Where several rules
match one record, the shortest interval wins, and the record has one schedule").

**Blocked by:** None (can start immediately). Gates 12.

**Status:** ready-for-agent

- [ ] Each matching record is emitted at most once per tick, at the shortest interval among the rules that match it
- [ ] A wildcard rule plus a single-Function rule no longer emits the same record twice per interval
- [ ] A newly installed rule with a shorter interval takes over the record's schedule
- [ ] Removing that rule falls the record back to the next shortest matching interval rather than to silence
- [ ] Rule identity is unchanged: the same message id with the same full selector tuple replaces the rule, whichever Client sent it
- [ ] Minus one still removes only the identical rule and succeeds even when the rule is absent or its target has gone; zero still restores the Payload type's own default
- [ ] Every scheduled report is a fresh observation with its own report sequence and observation time
- [ ] Capture: a wildcard rule plus a narrow rule producing one stream on the wire, not two
