# 01: Pin the dialect base and take the standard half from mainline

Tracked on GitHub as stopgap944/teensy_mavlink#7, closed here as a mirror.


**What to build:** A clean clone on a machine with any pymavlink installed generates the same dialect,
because both halves of it are now pinned and the standard half comes from mainline MAVLink definitions
rather than from whichever curated copy an installed library happens to ship. The Events family and the
Component-Information messages that the MAVLink-M documentation cites freely become present in the
generated set, so Events and Component Metadata stop being things this device cannot express and become
things it chooses not to implement. The device's own wire surface does not change at all.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Discovery, § Events; ADR-0003 (generated headers,
not vendored).

**Blocked by:** None (can start immediately).

**Status:** done — implemented and merged in e8f0016 (the base swap itself landed earlier in 699c89c);
both pins named in the ICD and Events/Component-Information recorded as expressible and
unimplemented; the wire-surface capture landed green in run B2 (bench-capture-bomb-surface-runB2.log)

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
- [x] One Bench link capture shows the same wire surface as before the swap: heartbeat, Function enumeration, a state report, the Safe separation countdown
      — .scratch/payload-protocol-conformance/bench-capture-bomb-surface-runB2.log (post-pass image at db12b82,
      19 claims 0 failures): its "wire surface over this run" claim PASSes the set-equality verbatim — "the message
      set is the set the prior capture recorded for this row (no kind added, none of the intended kinds missing)
      -> missing: [], extra: []" — and all four named surfaces are on the frames: HEARTBEAT ×25 at 1.0 s intervals;
      Function enumeration as the wildcard's two PAYLOAD_INFO records (fn 1 command-detonate, fn 2 proximity) plus
      PAYLOAD_CATALOGUE_STATUS pc=1 fc=2 (step 5); PAYLOAD_STATE ×67 throughout; the Safe separation countdown as
      PAYLOAD_MEASUREMENT kind=DURATION_REMAINING_S val=26.496 against the row's 30 s window (step 6c). The one
      documented movement across the swap is TIMESYNC's two added fields: the replies name their requester, 17 and
      18 bytes, targets (1,0) and (1,17) — steps 4a/4b, recorded as the swap's delta in ICD §14.
- [x] The interface control document's pinned-dialect section names both halves and both pins
      — ICD §1 "Dialect pin and header generation", docs/interface-control-document.md:32, the table
      at :38 naming both repos, both commits (`6375c34`, `4e2d89b8`) and both definition blobs;
      landed in e8f0016.
- [x] Events and Component Metadata recorded as now expressible and deliberately unimplemented
      — ICD §14 note "Now expressible, deliberately unimplemented",
      docs/interface-control-document.md:771 (the seven messages by id, and why none is emitted),
      plus the "Events, current event sequence, event bindings" row of the deliberately-not-sent
      table above it; landed in e8f0016.

## Comments

Landed in 699c89c (`chore: put the dialect definitions in deps/ and the payload manager in lib/`), which
moved the two definition repositories to `deps/` as submodules, moved the generated headers to
`deps/generated/include/mavlink/v2.0`, moved the module to `lib/payload_manager/`, and switched the standard
half from an installed pymavlink copy to pinned mainline. pymavlink now supplies only the generator.

What was left here was the two document items and the capture; e8f0016 landed the documents, and
run B2 (bench-capture-bomb-surface-runB2.log) closed the capture — see the box above. The capture
criterion needs one adjustment the
spec did not anticipate: the wire surface is not byte-identical across the swap, because `TIMESYNC` grew two
fields. A Client that parsed `TIMESYNC` positionally has to be told — e8f0016 says so in ICD §14
("What taking the standard half from mainline did to the wire surface").

