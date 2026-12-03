# 02: A resend returns the recorded status

**What to build:** A Client that lost an Activation's final status resends the request and finds out what
happened. Instead of a flat duplicate acknowledgement it receives the status the manager recorded — the
final stage and result for a finished request, the current stage for one still running — carrying the time
the manager originally produced it. This is the one case the resend mechanism exists for, and today it is
the one case answered wrongly.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Repeated Requests and Records, § Operations.

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [ ] A granted and finished request, resent under the same key, is answered with the recorded final stage and result rather than the duplicate pair
- [ ] The replay carries the recorded result time; a replay of a request for which no status has been sent yet carries the replay time
- [ ] A repeat of a request that is still running answers its current stage
- [ ] A repeat whose outcome is no longer held is answered with the unknown stage and the duplicate result
- [ ] A repeat that differs from the record in a field other than the key is answered with the unknown stage and the duplicate result
- [ ] A repeat neither re-executes the operation nor re-runs its checks: no second Unit spent, no second Safe separation window opened
- [ ] The operation-record capacity is raised to hold outcomes for a resending link, and stays documented as a capacity rather than contract
- [ ] Capture: a resend after the final status is answered with the recorded status on the wire
