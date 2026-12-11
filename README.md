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

## Running the firmware

The cross-build needs a Zephyr workspace and SDK; point `local.mk` at yours
(`WEST`, `ZEPHYR_BASE`, `ZEPHYR_SDK_INSTALL_DIR`) before the first build.

1. **Build** the image: `make teensy40` produces `build/teensy40/`.
   Variants build beside it — `make teensy40_uart` (bench link on pins
   0(RX)/1(TX)), `make teensy41-eth` (UDP Ethernet). The payload a bench
   image presents is a Kconfig choice (`CONFIG_PGM_PAYLOAD_BOMB` default,
   `FIREARM`/`DROPPER`): pass `-DCONFIG_PGM_PAYLOAD_DROPPER=y` through
   `west build` the way the matrix cells do.
2. **Flash**: `west flash -d build/teensy40`. The Teensy boards use west's
   `teensy` runner (it drives `teensy_loader_cli`); press the board's program
   button if the loader says no device is present. Other boards use their
   own runner (`west flash -d build/nucleo`, …).
3. **Open the bench link.** One transport is compiled in per image, chosen at
   build time (ADR-0008) — changing it is a reflash, not a runtime switch:
   - **USB CDC-ACM** (default Teensy builds): plug USB-C and the board
     enumerates as `/dev/cu.usbmodem*` at 115200 8N1. The Bench Client opens
     this node; note that with no host holding the port the device drops
     writes rather than queueing them, so the wire is quiet until the Client
     connects.
   - **UART** (`*_uart` builds): a USB-serial adapter on the board's
     `mavlink-uart` pins — Teensy pins 0(RX)/1(TX), cross-wired to the
     adapter — at the same 115200.
   - **Ethernet** (`teensy41-eth`): UDP on the board's static IPv4 (default
     `192.168.1.10`) and port `14550`; the device answers whichever peer
     last spoke.
4. **Watch the arm LED**: out while every Function is disarmed, lit while
   armed, fast-blinking once an Activation is running. It mirrors the
   heartbeat's state, so it is the quickest sign the payload chain moved.

## Running the Bench Client

One command runs the whole client side from a clean checkout:

```
make python-run
```

It creates the pinned venv (`make python-deps`), regenerates the Python
dialect from the same pinned definitions the C headers come from
(`make python-dialect`), and runs `python -m bench_client` under
`client_simulator`. With the venv and dialect already in place, run it
directly:

```
cd client_simulator
PYTHONPATH=src .client_venv/bin/python -m bench_client --check  # offline, no link needed
PYTHONPATH=src .client_venv/bin/python -m bench_client          # startup chain on the bench link
```

Four modes, one at a time:

- **default (`--startup`)** — run the startup chain unattended: greet the
  device, discover, run the TIMESYNC burst, then assert what it saw — the
  link answered, the clock replies echoed a marker this Client asked, named
  it as the requester, and came from the addressed component. Prints
  `== startup complete: N assertions held` or `== startup FAILED: …`.
- **`--interactive`** — draw the interface and drive one thing per key press
  until `q`: digits select Functions, `A`/`T`/`D`/`S` drive the lifecycle,
  `t` sends TIMESYNC, `-`-prefixed keys toggle report streams.
- **`--script FILE`** — replay a key script with inline expectations.
- **`--check`** — offline self-check (codec, discovery ladder, key map,
  clock math, record format) with no Bench link attached.

The connection is a positional argument, defaulting to the auto-discovered
`/dev/cu.usbmodem*` at 115200: `udp:14550` answers whichever peer speaks
(match the Ethernet build), `udpout:192.168.1.10:14551` dials one fixed
peer, `tcp:`/`tcpin:` and the `*6` forms cover the rest — `bench_client -h`
lists every form. Override `--sys`/`--comp` so two simulators can coexist on
one link. Each run stamps its artifacts (event log, metrics, session id)
under `docs/evidence/client-sim/` unless `--run-dir` says otherwise.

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
`matrix-trinket_m0_cdc-FIREARM`) builds a single cell.

**Excluded, with reasons recorded:** the Arduino Nano (ATmega4809, "Nano
Every") needs an AVR port, not a board file — the pinned Zephyr carries no
AVR architecture (#72). The Feather's USB-**host** mode waits for the
C-module port of the Bench Client and is owner-tracked.
