# 0004 — Modes are Functions, with arming per Function

Date: 2026-12-02
Status: accepted

## Context

The simulated payload has Modes: semi-auto and full-auto on the firearm, command-detonate
and proximity on the bomb, a single release on the dropper. An operator wants to arm one
Mode without committing to the other, and moving the operator's selection between Modes
must never disarm a live Store.

`PAYLOAD_ACTIVATION_PATTERN` has no private value range, unlike the measurement kind
enum: a vendor cannot invent a pattern and an unrecognised value must be treated as
unknown. So a Mode had to be expressed with the five standard patterns, not with a
pattern of its own.

The dialect has no payload-level state message, so a payload-wide arming state would have
to be mirrored from the Functions that actually have state.

## Decision

A **Mode is a Function of its own**: its own `function_id`, its own arming, its own
Activation, its own state report on the activation ladder. Nothing fans out — an arm or a
disarm addressed to a Function changes only that Function — so a Payload can be armed in
one Mode, in the other, or in both.

Arming is reported per Function and there is no mirrored or payload-level arming state.
`ACTIVATE` requires the addressed Function to be armed and is otherwise refused with a
wrong-state result.

What is genuinely payload-level — the one resource pool and the inhibit records — is
emitted under every Function that advertises the matching capability, and the Client
deduplicates on the record's own id.

## What this forecloses

- A private activation pattern. Modes are built from the standard patterns, so a Mode
  that needs a pattern the enum lacks needs a dialect change, not a local value.
- A payload-level or mirrored arming state on the wire. Adding one later duplicates
  renewal traffic and invites the two to disagree.
- Any wire record of which Mode the operator input drives. Selecting a Mode is a local act
  on the device that emits nothing at all, which is exactly why it can never disarm
  anything; a Client cannot read the selection back.
- The `HEARTBEAT.custom_mode` mirror as a source of truth. One heartbeat cannot show two
  Functions, so where they differ it carries the most advanced state, and a Client that
  needs per-Function state reads `PAYLOAD_STATE`.
- A per-Function resource quantity. One pool per Payload is what lets one magazine serve
  two Modes without a Client double-counting, and it is why the deduplication key is the
  resource id rather than the Function.
