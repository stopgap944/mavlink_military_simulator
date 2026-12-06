# 15: A shared pool reports its storage

Tracked on GitHub as stopgap944/teensy_mavlink#21, closed here as a mirror.


**What to build:** The shared-pool story the diagrams tell about a resource several Modes draw on together
becomes visible on the wire as a measurement, without pulling typed profile operations into scope. A Client
can watch the shared resource move by pulling one measurement, and can tell it apart from the Safe
separation countdown it already reports.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Querying and Streaming Reports and § Existing MAVLink
Services (a measurement carries only readings no standard message represents; the catalogue is the inventory);
the measurement kind in `deps/mavlink-military/military.xml`.

**Blocked by:** None (can start immediately).

**Status:** dropped — premise checked against the dialect and rejected; the reading it wanted is already on the wire

## Comments

Checked before any work was spent on it, and it does not hold:

- `PAYLOAD_MEASUREMENT_KIND` in `deps/mavlink-military/military.xml` has no storage entry at all. Its
  fourteen entries are `UNKNOWN`, `TEMPERATURE_C`, `VOLTAGE_V`, `DISTANCE_M`, `PRESSURE_PA`, `SPEED_M_S`,
  `ACCELERATION_M_S2`, `DURATION_S`, `CURRENT_A`, `POWER_W`, `FREQUENCY_HZ`, `DATA_RATE_BPS`,
  `DURATION_REMAINING_S` and `RESERVED`. There is no "storage-information kind" to publish.
- `STORAGE_INFORMATION` is the standard MAVLink storage message, and the protocol page mentions it exactly
  once: the *Shared Resource Exhausted* scene, where a recorder shares storage with a survey sensor. That
  scene is a `PROFILE` operation with `action_id`, `binding_id` and a JSON `input` — typed profile
  operations, which this pass puts out of scope.
- The clause ticket 15 cites is the one that argues against it. § Existing MAVLink Services:
  "`PAYLOAD_MEASUREMENT` carries only readings that no standard message represents". A shared Unit pool
  *is* represented by a standard message, so a measurement of it would duplicate rather than express.
- That message is already emitted and already captured. The firearm bench run shows
  `PAYLOAD_RESOURCE ... rem=0 cap=30 state=EXHAUSTED`
  (`.scratch/generic-payload-manager/bench-capture-firearm.md`), which is user story 31's reading, on the
  wire, with a transcript.

So story 31 is satisfied as things stand. The only duty left here is to say so in the interface control
document — that `PAYLOAD_RESOURCE` is the carrier for a shared pool, and that the storage scene in the
diagrams belongs to typed profile operations — which folds into ticket 17.

