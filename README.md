# teensy_mavlink

A simulated MAVLink payload: the Zephyr firmware that plays a military payload
on the bench, and the Bench Client that talks to it over the MAVLink-M
dialect.

## Layout

Two applications sit side by side at the root:

- `payload_manager_firmware/` — the Zephyr image for the device
- `client_simulator/` — the Bench Client

`deps/`, `docs/` and `scripts/` are shared — the MAVLink dialect is generated
once from pinned definitions and reaches the C headers and the Python module
alike.

## Building

`make test` runs the host suites, `make teensy40` cross-builds the default
image, `make boards` cross-builds the other supported boards, and
`make python-test` runs the client suite. Per-machine settings live in an
untracked `local.mk` (see `local.mk.example`).

### The hardware support matrix (`make matrix`)

`make matrix` is the scripted sweep whose green run is the definition of
"supported": every board × transport cell below, × the bomb, firearm and
dropper payload variants, every cell in the **modeling persona**
(`CONFIG_PGM_BENCH_PROFILE=n`) — the size the smallest chips see is the size
shipped to them. The Teensy 4.0/4.1 bench-persona builds (`make teensy40`,
`make teensy41`, …) continue alongside for the client-sim evidence flow.

| Board | CDC | UART | Ethernet |
|---|---|---|---|
| Teensy 4.0 | ✅ | ✅ | — |
| Teensy 4.1 | ✅ | ✅ | ✅ (UDP) |
| Portenta H7 | — (UART-only, #81) | ✅ | — |
| Feather RP2040 | ✅ | ✅ | — |
| Raspberry Pi Pico | ✅ | ✅ | — |
| Trinket M0 | ✅ (degraded, #82) | ✅ (degraded) | — |
| Nucleo F103RB | — | ✅ | — |

13 board × transport rows × 3 payloads = 39 cross-builds, each pristine in
its own tree under `build/matrix/`; the linker's region checks referee the
fit the way the Nucleo's 20 KB work (#42) did. The board-agnostic host
suites run once alongside the sweep, not per cell. `make -j<N> matrix` fans
the cells out, and `make matrix-<row>-<PAYLOAD>` (e.g.
`matrix-trinket_m0-cdc-FIREARM`) builds a single cell.

**Excluded, with reasons recorded:** the Arduino Nano (ATmega4809, "Nano
Every") needs an AVR port, not a board file — the pinned Zephyr carries no
AVR architecture (#72). The Feather's USB-**host** mode waits for the
C-module port of the Bench Client and is owner-tracked.
