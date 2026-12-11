# Payload Manager hardware matrix

Status: parked — spec settled 2026-12-08 by grilling; tickets and implementation in the
next session. Parent issue: stopgap944/mavlink_military_simulator#50.
Transport sibling: `.scratch/transports/spec.md`.

## Problem Statement

The firmware builds for three boards — teensy40, teensy41 and nucleo_f103rb — while the
bench shelf holds a Portenta H7, an Adafruit Feather RP2040, a Raspberry Pi Pico and an
Adafruit Trinket M0. Issue #50's original list predates the teensy41 board config and
includes an Arduino Nano that cannot run this firmware at all. There is no machine-checked
claim of which board × payload × transport combinations actually build.

## Solution

Build support — cross-compile green with size asserts satisfied — for every board that
runs the pinned Zephyr, across every payload variant and every transport the board
offers. One scripted matrix target proves the claim; bench flashing of the new boards
defers to a later sitting, and defects found on hardware then become issues.

## User Stories

1. As a bench engineer, I want the firmware to cross-build for the Portenta H7, so that
   the H7-class payloads can carry this Payload Manager.
2. As a bench engineer, I want the firmware to cross-build for the Adafruit Feather
   RP2040 and the Raspberry Pi Pico, so that the RP2040 boards on the shelf join the
   bench.
3. As a bench engineer, I want the Adafruit Trinket M0 to build in a degraded config if
   its 32 KB of RAM demands one, so that the smallest SAMD board is attempted honestly
   rather than optimistically.
4. As a bench engineer, I want every payload variant (bomb, firearm, dropper) to build on
   every supported board, so that choosing a board never corners me into one payload.
5. As a bench engineer, I want every CDC-capable board to also build a UART variant, so
   that each board is testable against a real flight controller's UART.
6. As a developer, I want one scripted matrix target whose green run is the definition of
   "supported", so that the claim is machine-checked rather than remembered.
7. As an integrator, I want size asserts to referee RAM-starved boards, so that a board
   that does not fit fails loudly the way the Nucleo's 20 KB fit work (#42) did.
8. As a developer, I want every excluded board to carry its recorded reason on the issue,
   so that exclusions are not rediscovered next quarter.
9. As a bench engineer, I want the Teensy 4.1 to offer the Ethernet build too, so that
   the board with a wired PHY gets the transport from the transports spec.
10. As a bench engineer, I want the matrix to target the modeling persona, so that the
    size the smallest chips see is the size actually shipped to them.

## Implementation Decisions

- **The bar is build-supported**: `west`/`make` cross-build green with size asserts
  satisfied, plus the board-agnostic host suites run once. All six devices are owned, but
  bench flashing is not required now; hardware defects found later become issues.
- **No custom board ports are needed**: the pinned Zephyr already carries upstream board
  definitions for `portenta_h7`, `feather_rp2040`, `rpi_pico` and `trinket_m0`.
- **Board × transport matrix** (transport selection per the transports spec):

  | Board | Transports in the matrix |
  |---|---|
  | Teensy 4.0 | CDC (today) + UART |
  | Teensy 4.1 | CDC (today) + UART + Ethernet |
  | Portenta H7 | CDC + UART; falls back to UART-only if its USB device stack misbehaves at bring-up |
  | Feather RP2040 | CDC + UART |
  | Raspberry Pi Pico | CDC + UART |
  | Trinket M0 | CDC + UART, degraded config allowed |
  | Nucleo F103RB | UART (today) |

- **Payload variants**: bomb, firearm and dropper build on every board.
- **The matrix is ~14 board-transport configurations × 3 payload variants ≈ 42
  cross-builds** under a scripted target (say `make matrix`); `make boards` grows to
  name the new boards.
- **Trinket M0 may degrade** (shrunken RX slab and pools, per the Nucleo #42 precedent);
  the size asserts are the referee and it is cut only if genuinely unfittable.
- **Epoch persistence stays per-board optional**: only teensy40 carries the ZMS settings
  story today; boards without persistent storage boot with a fresh epoch, the teensy41 and
  Nucleo precedent.
- **Matrix builds target the modeling persona** (bench persona off, ADR-0009); the
  Teensy 4.0/4.1 bench-persona builds continue alongside for the evidence flow.
- **Delivered and excluded**: Teensy 4.1 already landed and is struck from #50. The
  Arduino Nano (ATmega4809, "Nano Every") is excluded — the pinned Zephyr carries no AVR
  architecture, so it needs a port, not a board file; a follow-up issue tracks the AVR
  port question. Feather USB-**host** mode waits for the C-module port of the Bench
  Client and is tracked by the owner, not by a new issue.

## Testing Decisions

- Host suites are board-agnostic and run once; they grade the Payload Manager, not the
  board.
- The matrix cross-builds are the board tests for now; per-board bench validation comes
  later and captures evidence in the existing `docs/evidence/` style when it happens.
- A good ticket demo is a green `make matrix` (or its per-board subset) — no simulated
  hardware loops.

## Out of Scope

Bench flashing of the four new boards; runtime certification beyond build-green (payload ×
board soak runs); Feather USB-host mode; the AVR/mega4809 port; the bare-metal C port;
CAN; any board not on the issue list.

## Further Notes

- "Portena H7" in the original body is the Arduino Portenta H7.
- The Portenta H7's USB device stack on Zephyr is the one known bring-up risk; the
  UART-only fallback keeps its board slot valid either way.
- The glossary, ADR-0008 and ADR-0009 changes that accompany this spec live in the
  transports spec's Further Notes.
