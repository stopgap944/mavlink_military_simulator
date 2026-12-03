# 01: Pin the dialect base and take the standard half from mainline

**What to build:** A clean clone on a machine with any pymavlink installed generates the same dialect,
because both halves of it are now pinned and the standard half comes from mainline MAVLink definitions
rather than from whichever curated copy an installed library happens to ship. The Events family and the
Component-Information messages that the MAVLink-M documentation cites freely become present in the
generated set, so Events and Component Metadata stop being things this device cannot express and become
things it chooses not to implement. The device's own wire surface does not change at all.

**Clause:** `lib/docs/en/services/generic_payload.md` § Discovery, § Events; ADR-0003 (generated headers,
not vendored).

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [ ] The standard half is resolved from mainline definitions by pinned commit and file hash, and the generation step fails loudly when the checkout is not at the pin, the way the military half already does
- [ ] The Events family and the Component-Information messages are present in the generated dialect
- [ ] The host suite is green with no test weakened and no expectation relaxed to achieve it
- [ ] One Bench link capture shows the same wire surface as before the swap: heartbeat, Function enumeration, a state report, the Safe separation countdown
- [ ] The interface control document's pinned-dialect section names both halves and both pins
- [ ] Events and Component Metadata recorded as now expressible and deliberately unimplemented
