# 10: An indefinitely repeatable Function never completes

**What to build:** A Function that can be operated over and over without consuming anything reports each
operation as successfully completed but never reaches the spent-looking lifecycle state, so a Client cannot
mistake it for something used up. The dialect names the pattern; no row uses it yet.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (activation-pattern table, the
indefinitely-repeatable row: never the completed state).

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [ ] A Function configured with the indefinitely repeatable pattern completes each Activation with SUCCESS
- [ ] Its state after an Activation is armed, disarmed or inactive, and never completed
- [ ] It reports no resource and does not draw on the shared pool
- [ ] Activations repeated back to back all complete, with no exhaustion at any count
- [ ] Which row carries the indefinitely repeatable pattern is recorded in the interface control document
- [ ] Capture: two Activations in a row with no completed state and no resource report between them
