# Nucleo-F103RB: MAVLink over usart2 (Addendum) — Design

Date: 2026-07-29
Status: Approved for planning
Revises: `docs/superpowers/specs/2026-07-28-stm32-nucleo-multiboard-design.md`

## Purpose

The original Nucleo design routed MAVLink over `usart1` (PA9/PA10), wired
externally to a companion device, keeping `usart2` (the ST-Link virtual COM
port) as a plain debug console — mirroring the `Dronecode/nucleo-mavlink-m-demo`
reference. In practice, the Nucleo-64 board has exactly one USB connector,
belonging to the onboard ST-Link probe, which only bridges `usart2` to the
host. `usart1`'s pins are not wired to any connector on the board — reaching
them requires external wiring to a separate device. This meant plugging the
Nucleo into a computer via its single USB cable, as one would with the
Teensy, exposed no MAVLink traffic at all.

This addendum moves MAVLink onto `usart2`, so a single USB cable is
sufficient to get MAVLink from either board — matching Teensy's existing
one-cable experience. The trade-off, made deliberately here: Nucleo loses
its separate debug console, since MAVLink and console text cannot safely
share one wire.

## Scope

**In scope:**
- `boards/nucleo_f103rb.overlay`: change the `mavlink-uart` alias from
  `&usart1` to `&usart2`. Remove the now-unused `&usart1 { current-speed =
  <57600>; };` fragment — nothing references `usart1` after this change.
  No baud override needed for `usart2` — it already defaults to 115200 in
  the board's stock devicetree (`nucleo_f103rb.dts`).
- New `boards/nucleo_f103rb.conf`: `CONFIG_UART_CONSOLE=n` and
  `CONFIG_BOOT_BANNER=n`, so Zephyr's console subsystem never writes to
  `usart2` — otherwise the boot banner text (and any future `printk`) would
  inject non-MAVLink bytes into the same wire the host is parsing as a
  MAVLink stream.

**Explicitly out of scope (unchanged by this addendum):**
- `src/main.c`, `src/esad_state.c`/`.h`: no changes. The `mavlink-uart`
  devicetree alias introduced in the original design's Task 1 already makes
  the application code transport-agnostic — this addendum only changes
  which physical device the alias resolves to.
- Teensy: entirely unaffected. `boards/teensy40.overlay`,
  `boards/teensy40.conf`, and the Teensy build continue to work exactly as
  before — `mavlink-uart` still resolves to `cdc_acm_uart0`.
- `prj.conf`: unchanged (`CONFIG_UART_INTERRUPT_DRIVEN=y`, `CONFIG_GPIO=y`
  already there, common to both boards).

## Verification

- `west build -b nucleo_f103rb . --pristine` succeeds.
- `west build -b teensy40 . --pristine` still succeeds, unaffected.
- `tests/test_esad_state.c` still passes unmodified (untouched by this
  addendum).
- Manual bench check (documented, not automated): on Nucleo, MAVLink bytes
  (`HEARTBEAT`, `ESAD_STATE`) appear on the single USB-visible serial port,
  with no boot-banner or other console text preceding them.
