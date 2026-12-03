# 14: A Function activates on its own

**What to build:** A Self-activating Function actually does it: while armed it acts without waiting for a
request, and the report says the Function itself was the cause. The capability is already advertised on one
Function of the bomb row, so today the simulator promises a thing it never demonstrates — and a Client
reading the flag has no way to check it is being told the truth.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (self-activation and the change source of
the most recent lifecycle change), § Report Renewal and Display (a Self-activating Function is kept current
in any state).

**Blocked by:** 05 (The state report says what changed the lifecycle), 06 (Activations take real time, and
the stages show it).

**Status:** ready-for-agent

- [ ] A Function marked Self-activating acts while armed with no request from any Client
- [ ] The state change it causes reports a change source naming the Function itself, not the Client that armed it
- [ ] The self-activation field says whether the Function may act without a further request in the state it is in
- [ ] Its state is kept renewed while it is Self-activating, whether or not the Client installed a rule
- [ ] Its own act consumes a Unit the same way a requested Activation does, and the resource report shows it
- [ ] The Function that demonstrates it is recorded, and it is consistent with ADR-0004, which makes every Mode a Function with its own arming
- [ ] Capture: an unrequested state change on the wire, attributed to the Function
