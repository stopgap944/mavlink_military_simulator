# 01: Pin the dialect base and take the standard half from mainline

**What to build:** A clean clone on a machine with any pymavlink installed generates the same dialect,
because both halves of it are now pinned and the standard half comes from mainline MAVLink definitions
rather than from whichever curated copy an installed library happens to ship. The Events family and the
Component-Information messages that the MAVLink-M documentation cites freely become present in the
generated set, so Events and Component Metadata stop being things this device cannot express and become
things it chooses not to implement. The device's own wire surface does not change at all.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Discovery, § Events; ADR-0003 (generated headers,
not vendored).

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [x] The standard half is resolved from mainline definitions by pinned commit and file hash, and the generation step fails loudly when the checkout is not at the pin, the way the military half already does
      — `scripts/generate_dialect.sh` `PINNED_MAVLINK_COMMIT`/`PINNED_MAVLINK_BLOB` verified through
      `verify_pin()` alongside the military pair; drift off `4e2d89b8` exits 1 naming both the found and the
      pinned commit, and `ALLOW_UNPINNED_DIALECT=1` is the only override. Landed in 699c89c.
- [x] The Events family and the Component-Information messages are present in the generated dialect
      — `mavlink_msg_event.h`, `mavlink_msg_current_event_sequence.h`, `mavlink_msg_request_event.h`,
      `mavlink_msg_response_event_error.h`, `mavlink_msg_component_metadata.h`,
      `mavlink_msg_component_information.h` and `mavlink_msg_component_information_basic.h` all appear under
      `deps/generated/include/mavlink/v2.0/common/`, and `MAVLINK_MSG_ID_EVENT` 410,
      `CURRENT_EVENT_SEQUENCE` 411, `COMPONENT_METADATA` 397 and `COMPONENT_INFORMATION` 395 all resolve
      through `#include <military/mavlink.h>` alone.
- [x] The host suite is green with no test weakened and no expectation relaxed to achieve it
      — ten suites pass on the mainline base with no existing assertion loosened. One message in use changed
      shape: mainline `TIMESYNC` carries `target_system` and `target_component`, which ArduPilot's curated
      copy did not. The manager answers a request addressed to its requester, and
      `test_payload_manager.c::test_timesync_request_is_answered_on_the_report_clock` gained two assertions
      for it rather than losing one.
- [ ] One Bench link capture shows the same wire surface as before the swap: heartbeat, Function enumeration, a state report, the Safe separation countdown
- [ ] The interface control document's pinned-dialect section names both halves and both pins
- [ ] Events and Component Metadata recorded as now expressible and deliberately unimplemented

## Comments

Landed in 699c89c (`chore: put the dialect definitions in deps/ and the payload manager in lib/`), which
moved the two definition repositories to `deps/` as submodules, moved the generated headers to
`deps/generated/include/mavlink/v2.0`, moved the module to `lib/payload_manager/`, and switched the standard
half from an installed pymavlink copy to pinned mainline. pymavlink now supplies only the generator.

What is left here is the two document items and the capture. The capture criterion needs one adjustment the
spec did not anticipate: the wire surface is not byte-identical across the swap, because `TIMESYNC` grew two
fields. A Client that parsed `TIMESYNC` positionally has to be told.

