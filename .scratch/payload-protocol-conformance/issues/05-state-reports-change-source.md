# 05: The state report says what changed the lifecycle

**What to build:** Every `PAYLOAD_STATE` says what moved the Function into the state it is reporting, and
who, when a request did it. Today the field that carries the cause is never set, so a Client cannot tell
its own arming from another Client's, from the Payload's own act, or from manager policy.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (`PAYLOAD_STATE` carries the change
source and the requester of the most recent lifecycle change).

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [ ] A lifecycle change caused by a request reports a change source of REQUEST together with that request's requester system and component ids
- [ ] A change caused by the manager itself reports the matching source and does not carry a stale requester identity
- [ ] The fields name the most recent lifecycle change, not the first one since startup
- [ ] A state report produced by the Renewal duty repeats the cause of the change it is repeating, not a fresh one
- [ ] An arming caused by one Client and an Activation caused by another are distinguishable on the wire
- [ ] Capture: a state report after an arming carries the requesting Client's ids
