# Teensy 4.1 Board Support — Design

Date: 2026-07-29
Status: Approved for planning

## Purpose

This firmware currently targets Teensy 4.0 and Nucleo-F103RB. Add Teensy 4.1
as a third build target, with identical firmware behavior to Teensy 4.0
(MAVLink over USB CDC-ACM, same ESAD state machine, same HEARTBEAT, same
arm-state LED) — no use of Teensy 4.1-specific hardware (Ethernet, SD card,
extra pins).

## Research findings

Zephyr has native Teensy 4.1 board support (`boards/pjrc/teensy4/teensy41.dts`,
already present in this project's Zephyr workspace). Critically,
`teensy41.dts` does `#include "teensy40.dts"` at the devicetree level —
inheriting Teensy 4.0's `zephyr_udc0`/`usb1` label (the USB device
controller our `mavlink-uart` alias attaches a CDC-ACM node to), its `led0`
alias, and its console UART, all unchanged. Teensy 4.1's own additions
(bigger flash, Ethernet, SD card) are all things this firmware overlay
doesn't touch.

USB identity: Teensy 4.0 and Teensy 4.1 share the same VID:PID
(`0x16C0:0x0483`) for USB Serial mode, per PJRC's own
`cores/teensy4/usb_desc.h`/`.c` — confirmed directly from source, not
assumed. (PJRC distinguishes the two models via a different `bcdDevice`
field for their own upload tooling, not via VID:PID — irrelevant to this
firmware.) So `boards/teensy40.conf`'s existing VID/PID values are already
correct for Teensy 4.1 too, unchanged.

## Scope

**In scope:**
- `boards/teensy41.overlay` (new): identical content to
  `boards/teensy40.overlay` — same `&zephyr_udc0 { cdc_acm_uart0 {...}; };`
  node and `mavlink-uart` alias pointing at it.
- `boards/teensy41.conf` (new): identical content to
  `boards/teensy40.conf` — same USB CDC-ACM Kconfig, same VID/PID
  (`0x16C0`/`0x0483`, confirmed correct for both models above).
- Verification: `west build -b teensy41 . --pristine` succeeds, and the
  existing `teensy40`/`nucleo_f103rb` builds still succeed unaffected
  (regression check — no shared file changes touch them).

**Explicitly out of scope:**
- Any Teensy 4.1-specific hardware (Ethernet, SD card via `usdhc1`, extra
  GPIO).
- Any change to `src/main.c`, `src/esad_state.c`/`.h`, `CMakeLists.txt`,
  `prj.conf`, or any Nucleo/Teensy 4.0 board file — the `mavlink-uart`/
  `led0` alias abstraction already makes the application code
  board-agnostic; this is purely a new pair of board-specific files.

## Testing

- `west build -b teensy41 . --pristine` succeeds.
- `west build -b teensy40 . --pristine` and
  `west build -b nucleo_f103rb . --pristine` still succeed (unaffected).
- `tests/test_esad_state.c` still passes unmodified (untouched by this
  plan).
