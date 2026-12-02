# 0007 — The bomb does not advertise PROTECTIVE

Date: 2026-12-02
Status: accepted

## Context

`PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE` says the armed or active state protects the vehicle
or the people around it — a recovery parachute that crash detection releases, say. Its
practical effect on the wire is that a disarm or deactivate of that Function removes the
protection, so it is not a stop and gets none of the exceptions a stop has.

The bomb is the opposite case: it is a hazard while armed, not a protection, and the
operator behaviour wanted from it is the on-the-ground caution that tells whoever handles
the vehicle that the store may act on its own.

The generic protocol's own text also pins the safe-and-arm function type to single-use
activation and ties its disarm path to the ESAD messages, which no longer ride the
connector.

## Decision

No Function on any of the three payload types advertises `PROTECTIVE`. The bomb's
proximity Function advertises `SELF_ACTIVATING` and command-detonate does not; a disarm
stays a stop, and a stop arriving during an Activation preempts it.

For the same reason the bomb's two Functions are typed `PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED`
rather than the standard `ELECTRONIC_SAFE_AND_ARM`, and their meaning travels in the
reverse-domain keys named in the interface control document.

## What this forecloses

- The dialect's protective client behaviour for this payload: "needs attention unless a
  current report shows it protecting" is not exercised, so a Client written only against
  the bomb will not have proved that path.
- The protective exception on disarm and deactivate. If the bomb ever is marked
  protective, a disarm stops being a stop and the preemption semantics chosen here have to
  be re-examined, not just the flag.
- Using the standard `ELECTRONIC_SAFE_AND_ARM` type while the ESAD binding is off the
  connector. Adopting it later means either the ESAD disarm path coming back or the
  dialect's binding being revised.
- Any claim that the bomb is safe-handling on the ground from this flag. The caution comes
  from `SELF_ACTIVATING` and its own text, so removing `PROTECTIVE` costs nothing there.
