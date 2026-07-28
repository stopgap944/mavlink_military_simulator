# Multi-Board Support: STM32 Nucleo-F103RB alongside Teensy 4.0 — Design

Date: 2026-07-28
Status: Approved for planning

## Purpose

This firmware currently targets only the Teensy 4.0. The goal is to add
STM32 Nucleo-F103RB as a second supported board, sustaining the existing
Teensy behavior unchanged, without forking the application logic per board.
`esad_state.c`'s arming/fault-latch/arm-delay-window state machine (see
`docs/superpowers/specs/2026-07-27-esad-mavlink-military-design.md`) is
hardware-independent already and needs no changes; this design is scoped to
making the transport/board-facing parts of `main.c` portable, plus two small
additive features (a MAVLink `HEARTBEAT` and an arm-state LED) motivated by
a reference implementation.

Zephyr has native multi-board support built around per-board devicetree
overlays and Kconfig fragments (`boards/<BOARD>.overlay`, `boards/<BOARD>.conf`),
auto-merged over the app's base `prj.conf` at build time based on
`west build -b <board>`. This design uses that mechanism rather than any
custom build-system abstraction.

## Reference

A working reference sketch,
[`Dronecode/nucleo-mavlink-m-demo`](https://github.com/Dronecode/nucleo-mavlink-m-demo)
(`nucleo_mavlink_m/nucleo_mavlink_m.ino`), demonstrates a MAVLink-M ESAD
peripheral running on bare Arduino-framework Nucleo-F103RB. Two things from
it inform this design:

- **UART topology**: MAVLink traffic rides a UART (USART1, PA9/PA10) that is
  wired externally to a companion device (flight controller or host
  USB-serial adapter) and is kept entirely separate from USART2, which stays
  as the ST-Link virtual-COM-port debug console. This mirrors how Teensy
  already separates its MAVLink transport (`cdc_acm_uart0`, USB CDC-ACM)
  from its console (`lpuart6`) — the two boards already share the same
  "MAVLink UART is not the console UART" shape, just with different
  concrete devices.
- **Behavior**: HEARTBEAT emission at 1 Hz and an arm-state LED. Both are
  ported into this design (see "New behavior" below). The demo's simplified
  arming logic (direct `arming_request` → `arming_status` echo, no
  fault-latch or arm-delay-window check) is **not** ported — it would
  regress the safety-relevant behavior our `esad_state.c` already
  implements correctly.

## Scope

**In scope:**
- A portable `mavlink-uart` devicetree alias, resolved per-board, replacing
  the hardcoded `DT_NODELABEL(cdc_acm_uart0)` lookup in `main.c`.
- A new `boards/nucleo_f103rb.overlay` enabling `&usart1` (pinctrl, 57600
  baud, matching the reference) as that board's `mavlink-uart`.
- Splitting `prj.conf` into common settings plus a new `boards/teensy40.conf`
  holding the USB CDC-ACM-specific Kconfig currently in `prj.conf`.
  Nucleo needs no equivalent Kconfig fragment — its console
  (`zephyr,console = &usart2`) and defaults are untouched.
- MAVLink `HEARTBEAT` (msgid 0, common dialect) sent at 1 Hz,
  `MAV_TYPE_GENERIC` / `MAV_AUTOPILOT_INVALID` / `MAV_STATE_ACTIVE`. This is
  additive to, and independent of, the existing 1 Hz periodic `ESAD_STATE`
  re-send already in `main.c` — the two "1 Hz" behaviors are unrelated
  messages that happen to share a period.
- `ESAD_MAV_SYSTEM_ID`/`ESAD_MAV_COMPONENT_ID` (`src/main.c:12-13`), currently
  `1`/`1` and already used to pack outgoing `ESAD_STATE` messages, change to
  `2`/`190` to match the reference demo. This **is** a behavior change to
  existing traffic, not a new addition: `HEARTBEAT` and `ESAD_STATE` must
  report the same MAVLink system/component identity, since both come from
  the same device — adopting `2`/`190` only for the new `HEARTBEAT` while
  leaving `ESAD_STATE` at `1`/`1` would make the device appear as two
  different MAVLink systems to a GCS or PX4.
- An arm-state LED via the `led0` devicetree alias (already present on both
  `teensy40.dts` and `nucleo_f103rb.dts` — no new per-board alias needed):
  solid on when `arming_status == MAVLINK_M_ESAD_ARMING_ARMED`, off
  otherwise. Driven directly from the existing `esad_sim_state`, no
  state-machine changes.
- Build verification: the app must build cleanly for both
  `west build -b teensy40` and `west build -b nucleo_f103rb`.

**Explicitly out of scope:**
- The reference demo's simplified arming logic (see "Reference" above).
- Any change to `esad_state.c`'s state machine, timing, or fault-latch
  behavior.
- Physical wiring/companion-device setup for the Nucleo's `usart1` link
  (documented as a prerequisite for bench use, not built by this firmware).
- Flashing/debugging tooling (ST-Link flashing, `west flash` config) beyond
  what Zephyr's board support already provides.

## Architecture

### Devicetree: `mavlink-uart` alias

Each board overlay defines an `aliases { mavlink-uart = &<device>; };` node:

- `boards/teensy40.overlay`: `mavlink-uart = &cdc_acm_uart0;` (existing
  device, now aliased instead of referenced by node label directly).
- `boards/nucleo_f103rb.overlay` (new): enables `&usart1` with
  `pinctrl-0 = <&usart1_tx_pa9 &usart1_rx_pa10>` at 57600 baud, and aliases
  `mavlink-uart` to it.

`src/main.c` changes its device lookup from
`DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart0))` to
`DEVICE_DT_GET(DT_ALIAS(mavlink_uart))`. This is the only change needed to
make the transport board-agnostic — no `#ifdef`s in application code.

### Kconfig split

Zephyr auto-merges `boards/<BOARD>.conf` on top of `prj.conf` for the board
passed to `west build -b`. Move the USB-specific lines
(`CONFIG_USB_DEVICE_STACK`, `CONFIG_USB_CDC_ACM`, `CONFIG_USB_DEVICE_VID`,
`CONFIG_USB_DEVICE_PID`, `CONFIG_USB_DEVICE_INITIALIZE_AT_BOOT`,
`CONFIG_USB_CDC_ACM_RINGBUF_SIZE`) out of `prj.conf` into
`boards/teensy40.conf`. `prj.conf` keeps only
`CONFIG_UART_INTERRUPT_DRIVEN=y`, needed by both boards. No
`boards/nucleo_f103rb.conf` is required — its defaults already provide
`CONFIG_SERIAL=y` and a working console on `usart2`, and nothing here
touches that.

### Build system

No `CMakeLists.txt` changes. Both boards build the same
`target_sources(app PRIVATE src/main.c src/esad_state.c)` — board selection
is entirely a `west build -b <board>` argument.

### New behavior: HEARTBEAT and LED

Both additions live in `main.c` (or a small new helper, e.g.
`src/mavlink_io.c`, if `main.c` would otherwise grow unwieldy — left to
implementation planning) and reuse the existing MAVLink TX plumbing already
used for `ESAD_STATE`:

- `ESAD_MAV_SYSTEM_ID`/`ESAD_MAV_COMPONENT_ID` change from `1`/`1` to
  `2`/`190` and are reused, unchanged, for the new `HEARTBEAT` pack call —
  both messages report the same identity, since both originate from the
  same device.
- The LED GPIO (`DT_ALIAS(led0)`, configured via `gpio_dt_spec` +
  `gpio_pin_configure_dt`) is set from `esad_sim_state.arming_status` at the
  same point where `ESAD_STATE` is (re-)sent, so it never lags the
  telemetry it mirrors.

## Testing

- `tests/test_esad_state.c` is unaffected — it exercises `esad_state.c`
  directly and has no board or transport dependency.
- Build verification (manual or scripted): `west build -b teensy40 -p` and
  `west build -b nucleo_f103rb -p` must both succeed from a clean build
  directory.
- Manual bench check (documented, not automated): on Nucleo, confirm
  HEARTBEAT and `ESAD_STATE` bytes appear on `usart1` (not `usart2`), and
  that `usart2` continues to carry only console text — verifying the two
  UARTs stay properly separated.
