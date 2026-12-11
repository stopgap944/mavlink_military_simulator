# 0009 — The bench persona is a defconfig switch, not a code branch

Date: 2026-12-08
Status: accepted

## Context

The fault profile and seed, the bench time scale, and the injected-fault Inhibit record
are bench apparatus: they exist to exercise the protocol and the Client, not to model the
payload. Image size decides which chips can carry the firmware — the hardware matrix
(#50) reaches a 32 KB-RAM Trinket M0, and a bare-metal C port may follow — so the
apparatus must be out of the shipped-by-default image, but without forking the tree into
a "modeling" copy and a "bench" copy that drift.

## Decision

One compile-time switch, `CONFIG_PGM_BENCH_PROFILE`, gates the bench apparatus.

- The **modeling persona** builds with the switch off and dead-strips the apparatus. It is
  the target of the hardware × payload × transport matrix.
- The **bench persona** (switch on) keeps building from the same source tree via a
  defconfig, on the Teensy 4.0 and 4.1 today, for the client-sim evidence flow.
- Personas differ by configuration only. No file fork, no `#ifdef`-divergent behaviour
  paths beyond the gated apparatus itself.

## What this forecloses

- Shipping fault-injection code in the minimal modeling image.
- A runtime toggle for the apparatus in the modeling build — it is compiled out, and a
  modeling board that wants injected faults reflashes the bench persona.
- Transport-level failure injection (link flap, junk mid-stream) being part of either
  persona today; it is a follow-up issue.

## Update — 2026-12-09 (issue #73)

The follow-up landed. Bench link flap and mid-stream junk are now injected at the
transport seam (`PGM_LINK_FLAP_PERIOD_MS`, `PGM_LINK_FLAP_DOWN_MS`, `PGM_JUNK_PERIOD_MS`,
all under `if PGM_BENCH_PROFILE`), so the foreclosed item above is lifted for the **bench
persona only**: the apparatus sits behind this ADR's own switch, and the modeling persona
still compiles it out of the shipped image, exactly as the decision intended.
