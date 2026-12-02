# 0001 — The Payload owns its Payload Manager, one component id per Payload

Date: 2026-12-02
Status: accepted

## Context

The bench device used to speak `ESAD_STATE` and receive `ESAD_ARMING` as a device
reporting to a Payload Manager somewhere else. That put it on the wrong side of the
connector: the drone is meant to speak one uniform protocol to any payload, and a
payload that has to be told where its manager lives is not a payload the drone can
enumerate.

MAVLink assigns no system and component ids at runtime. The dialect's
`MAV_CMD_DO_SET_SYS_CMP_ID` is unfinished and absent from the generated headers, so
the ids a payload answers on are fixed when the image is built.

## Decision

The Teensy is its own **Payload Manager**. It sits on the payload side of the bench
link, owns the `payload_id` and `function_id` values of the Payload it presents,
publishes them, answers queries and processes operation requests.

One component id per Payload: a single component presents every Function of its
payload rather than one component per Function, and it is the pairing of one drone
with one payload, so neither a Gateway nor a router appears on the bench link.
System and component ids stay statically configured — system 2, component 190.

## What this forecloses

- More than one Payload per firmware image. A second payload needs its own component
  id, and the image presents exactly one.
- One component per Function: Functions share the payload's component, so the
  payload-level resource pool and the payload-level inhibit records have to be filed
  under each advertising Function and deduplicated by the Client on its own key.
- Runtime id assignment, until `MAV_CMD_DO_SET_SYS_CMP_ID` is finished and appears in
  the generated headers. Hot-swapping a payload means the ids are already agreed.
- A payload-level arming state of its own. The dialect has no payload-level state
  message and none is invented here; see ADR-0004.
- Anything on the bench link that has to preserve an owning manager's identity,
  because there is nothing between the two ends to forward.
