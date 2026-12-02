# 0006 — Signing sits behind a switch that defaults to off

Date: 2026-12-02
Status: accepted

## Context

The dialect mandates signing for the link. It also explicitly names a bench or simulation
as a setup without authentication, which is the basis for not requiring signing on this
bench today.

Key distribution is out of scope everywhere: there is no well-known bench key and no
standard assignment mechanism, so a device cannot be brought to a shared secret by the
protocol alone.

The failure mode worth designing against is a half-enabled switch. A device that signs
outbound while insisting on signed inbound silently discards the only traffic a bench host
that does not sign can produce, and the link looks dead in one direction only.

## Decision

Signing exists behind one configuration switch, `pm_config.signing_enabled`, which is off.
The same switch owns both directions: it sets `MAVLINK_SIGNING_FLAG_SIGN_OUTGOING` and it
arms the inbound rule, so the two can never disagree and strand the bench link. While it
is off every unsigned frame is accepted; while it is on only `SETUP_SIGNING` passes
unsigned, and a dropped frame gets no answer.

The signing timestamp is fed from the same instance-monotonic clock the reports stamp, so
the device has one time source. The freshness window is chosen rather than inherited, and
key material is a placeholder the integrator fills.

## What this forecloses

- A secure-payload deployment without a separate key-provisioning effort. Nothing in this
  image exchanges or derives a key.
- Independent control of the two directions. A device cannot sign outbound while accepting
  unsigned inbound, and no configuration asks for that.
- A bench peer on a different clock basis running with signing on. A counter starting near
  zero against a peer at wall-clock time is rejected outright with `OLD_TIMESTAMP` and the
  stream never establishes, so the link stays closed until the bases agree. With the switch
  off — the default — the device is not stranded in the other direction.
- Any claim of interoperability with a real ground station or viewer. The dialect's signing
  requirement stays a deviation on this bench until a peer that provisions keys is wired to
  it.
- A Kconfig knob. Turning signing on is a change to the payload table, not a build-time
  option, so an image for a drone is unsigned without anyone having to remember to turn a
  option off.

## Amendment (review round, 2026-12-02)

The foreclosed item stands foreclosed only until the review round asked for signing to be
one configuration change away. `CONFIG_PGM_SIGNING_ENABLED` (default off) raises
`pm_config.signing_enabled` for that build, so a bench run turns signing on with one build
flag and no edit to the payload table; a table that declares signing keeps it either way.
Everything else in this record still holds: the switch is one and off by default, owns both
directions, and an image that says nothing builds unsigned. Key provisioning, the clock
basis and the freshness window are untouched by the knob.
