# 04: A stale Instance is refused

**What to build:** A request naming an Instance the Payload Manager is no longer on is refused instead of
silently served, and the refusal names the epoch that is current so the Client can adopt it without a
second round trip. A request the old Instance had already accepted ends as a failure with the same reason
rather than being carried out on a replacement Payload that never heard of it. Note that epoch 0 counts as
stale, which is a change for the Client side as much as for the simulator.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Processing Order step 8, § Instance Changes.

**Blocked by:** None (can start immediately). Related to 03: the refusal is what makes the probe worth
sending, but neither gates the other.

**Status:** ready-for-agent

- [ ] A request naming Instance epoch 0 is refused with STALE_INSTANCE
- [ ] A request naming an epoch that is not current is refused with STALE_INSTANCE and names the current epoch
- [ ] A refused-stale request does not execute: no Unit spent, no state change, no window opened
- [ ] A request the current Instance had accepted ends FAILED with STALE_INSTANCE when the Instance goes away beneath it, and is never carried out on the replacement
- [ ] The status still answers its own request whatever epoch it names
- [ ] The bench harness sends the Instance it has adopted instead of epoch 0, and its existing scenarios stay green
- [ ] Capture: a stale-epoch request refused with the current epoch on the wire
