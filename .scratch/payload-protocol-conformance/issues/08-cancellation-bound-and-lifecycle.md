# 08: Cancellation has a bound and a life cycle

**What to build:** Asking the manager to stop an outstanding Activation gets an answer inside the declared
bound, and the answer can be a refusal that says the device has not decided yet — with the decision still
arriving, and still taking effect, afterwards. Before this ticket the exchange has no room to be interesting:
nothing runs long enough to be cancelled while it is running.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Stops (the response bound, the refusal at the bound,
a later decision reported with the cancelling and cancelled stages).

**Blocked by:** 06 (Activations take real time, and the stages show it).

**Status:** ready-for-agent

- [ ] A cancel for a running Activation is answered within the declared bound
- [ ] When the device has not decided by the bound, the answer reports the current stage with the cancel-refused result
- [ ] While a decision is pending the cancelling stage is reported, and the cancelled stage when it lands
- [ ] A decision after the bound still takes effect and is reported, and the Activation does not also complete
- [ ] A stop that ends an outstanding Activation still reports CANCELLED with PREEMPTED, naming who sent the stop and the cause of the change
- [ ] A cancel for a request that is not outstanding is refused without disturbing the outstanding one
- [ ] A cancel for a request that never existed is answered from the record rules, not treated as a success
- [ ] Capture: a cancel accepted and then the cancelled status, both on the wire
