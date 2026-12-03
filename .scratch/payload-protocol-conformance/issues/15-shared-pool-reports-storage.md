# 15: A shared pool reports its storage

**What to build:** The shared-pool story the diagrams tell about a resource several Modes draw on together
becomes visible on the wire as a measurement, without pulling typed profile operations into scope. A Client
can watch the shared resource move by pulling one measurement, and can tell it apart from the Safe
separation countdown it already reports.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Querying and Streaming Reports and § Existing MAVLink
Services (a measurement carries only readings no standard message represents; the catalogue is the inventory);
the measurement kind in `deps/mavlink-military/military.xml`.

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [ ] The row whose Modes share a pool publishes a measurement of the storage-information kind alongside that pool
- [ ] It is sent on request and on schedule, and outside the schedule only when its validity or its health changes
- [ ] A change-driven measurement report is throttled to at most once per half its validity period, and comes from the reserve
- [ ] It is pullable by its own measurement selector and is not conflated with the Safe separation countdown
- [ ] Its value moves with the pool, so a Client can see the shared resource change without watching the resource report
- [ ] A listed measurement with no report for the current Instance is treated as not reported, never as a default value
- [ ] Capture: the storage measurement pulled by its own selector on the wire
