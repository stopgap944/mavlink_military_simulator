# 03: The epoch probe is refused, not completed

**What to build:** When a Client sends the probe — an operation request with the no-operation operation —
to find out which Instance it is talking to, the answer is the refusal the Processing Order promises, not a
successful completion. The probe changes nothing and completes nothing; it exists so its status can name
the current Instance epoch.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Processing Order step 6, § Instance Changes.

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [ ] A request carrying the no-operation operation is answered with stage REJECTED and result UNSUPPORTED
- [ ] The refusal carries the current Instance epoch so the Client can still adopt it
- [ ] The probe changes nothing: no state change, no Unit spent, no Inhibit record touched
- [ ] The refusal is answered under the request's own status key, so the Client can match it
- [ ] The bench harness reads the refusal as the expected probe answer instead of a success
- [ ] Capture: the probe answered REJECTED with UNSUPPORTED on the wire
