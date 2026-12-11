# 0002 — The ESAD track lives below the connector

Date: 2026-12-02
Status: accepted

## Context

The device used to carry `ESAD_STATE` and `ESAD_ARMING` on the USB link that stands in
for the drone-to-payload connector. That put the ESAD detail on the wrong side of the
connector: the drone speaks one uniform protocol to any payload, while the real arming
hardware below the payload's own boundary uses a strict, well-established comms spec
that its manufacturers will not replace.

The ESAD message set is also incomplete for the operations that matter. It has no way
to command detonation, and no status value covering every state a Store can hold.

## Decision

Generic payload traffic is the only thing on the connector. The ESAD-specific messages
drop below it and become device behaviour:

- No ESAD-specific message is put on the bench link at all, and the device sends no
  status frame of its own alongside the generic ones. This board has one UART and
  routes nothing to a debug link, so the ESAD messages are absent from the wire rather
  than relocated to a second one.
- The ESAD state module is dropped, not demoted: `src/esad_state.c`, `src/esad_state.h`
  and the `esad_state` test target are deleted, because once `ESAD_ARMING` left the
  connector nothing drove the module. Its arm-delay countdown became the Safe separation
  timer inhibit record plus its linked remaining-time measurement; its thirty seconds
  became device data in `pm_config.safe_separation_duration_usec`; its
  arming/ignition/pin fields became the activation ladder.
- `ESAD_LOCAL_REQUEST_EXECUTE` (2) is deleted rather than translated. It was never part
  of the upstream `MAVLINK_M_ESAD_ARMING_REQUEST` enum (pinned commit), which defines only
  `NONE` (0),
  `ARM` (15) and `DISARM` (51); it was this project's invented third value for "fire, as
  distinct from arm". The generic model already says it: `PAYLOAD_OPERATION_ACTIVATE`.
- The board layer neither assembles nor decodes an ESAD frame. An `ESAD_ARMING` arriving
  inbound is ignored by the core, which is what a legacy frame on the connector should do.

## What this forecloses

- A Client reading payload state off `ESAD_STATE`. Everything a drone needs now travels
  in the generic reports, so a state the generic set cannot express is a protocol gap
  rather than something to hang on an ESAD field.
- A debug view on the connector itself. Observing device-internal detail needs a second
  link this board does not have.
- The local "fire" request as a third arming request value. A future ESAD-side
  extension has to justify itself against the generic operation set first.
- Nothing about the module's return: because no code path pretends the ESAD frames are on
  the connector, the module can come back below the payload boundary without touching the
  contract.
