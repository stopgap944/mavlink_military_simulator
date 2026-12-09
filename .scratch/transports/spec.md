# Payload Manager over a chosen link

Status: parked — spec settled 2026-12-08 by grilling; tickets and implementation in the
next session. Parent issue: stopgap944/mavlink_military_simulator#52.
Hardware matrix sibling: `.scratch/hardware-support/spec.md`.

## Problem Statement

The firmware speaks MAVLink-M over exactly one hardcoded link per board: USB CDC-ACM on
the Teensys, USART2 on the Nucleo. The byte plumbing sits inline in the application
against Zephyr's UART API, so every other wire — the UART a real flight controller
actually uses, the Ethernet a Teensy 4.1 carries — needs the application rewritten rather
than configured. The Bench Client is already ahead of the device: its connection strings
dial serial, UDP and TCP endpoints today.

## Solution

One active transport per firmware build, chosen at compile time the way the payload
variant already is: UART, USB CDC, or Ethernet. A thin transport module carries bytes and
a link-present signal; the Payload Manager core stays byte-free. Teensy 4.1 gets an
Ethernet build speaking UDP over a static IPv4 and a static IPv6, and the Bench Client
learns explicit `udp6:` and `tcp6:` connection schemes. The bench apparatus (fault
profile and friends) moves behind one compile-time switch so the modeling build compiles
to its smallest size. The device and one Client share exactly one link, whichever
transport carries it.

## User Stories

1. As a bench engineer, I want to select the link at build time from Kconfig instead of
   editing code, so that bringing up a board is a configuration change and not a patch.
2. As a bench engineer, I want every CDC-capable board to also build a UART variant, so
   that I can wire the device straight into a real flight controller's UART.
3. As a bench engineer, I want the Teensy 4.1 to speak MAVLink over Ethernet at a static
   address, so that I can exercise the link with no USB stack in the path.
4. As a bench engineer, I want the Ethernet build reachable over IPv6 as well as IPv4,
   so that I can prove the Client and the device interoperate on both families.
5. As a Client operator, I want `udp6:` and `tcp6:` connection strings that accept a
   `%scope` link-local suffix, so that dialing an IPv6 endpoint is explicit at the CLI.
6. As a Client operator, I want `--help` to list every accepted connection form with an
   example, so that I do not read transport source to find the hooks.
7. As a Client operator, I want my existing IPv4 and serial connection strings to work
   unchanged, so that evidence records and muscle memory survive.
8. As a protocol engineer, I want the Payload Manager core to stay free of I/O and driver
   references, so that the host suites keep grading it with no transport present.
9. As a protocol engineer, I want link presence taken only from hardware that offers it —
   DTR on CDC, PHY carrier on Ethernet, always-up on bare UART — so that the link-loss
   Inhibit record never lies and never invents a timeout.
10. As a size-conscious integrator, I want the bench apparatus dead-stripped from the
    modeling build, so that the smallest chips can hold the firmware.
11. As a bench engineer, I want the Teensy 4.0 and 4.1 bench-persona builds to survive
    from the same tree, so that the client-sim evidence flow keeps running.
12. As a firmware developer, I want the transport seam in its own module with the
    application as composition root, so that adding a transport does not swell one file.

## Implementation Decisions

- **Transport is a Kconfig choice** (UART / CDC / ETH), default set per board config, in
  the style of the existing payload-variant knobs. Exactly one transport is compiled in;
  concurrent transports are out.
- **A thin transport module** sits between the wire and the composition root: open, poll,
  read, write, link-present. The file-tree split into libs/modules/drivers/src waits for
  a second module to need a home; until then the transport files are the only new
  boundary.
- **The payload_manager core is untouched**: zero I/O, message-level entry points,
  host-testable exactly as today.
- **Ethernet lands on Teensy 4.1 first** — its device tree in the pinned Zephyr already
  wires the ENET MAC (RMII), MDIO and a DP83825 PHY. UDP socket; static IPv4 and static
  IPv6, both Kconfig-settable.
- **The static IPv6 is applied at init through the runtime API** (`net_if_ipv6_addr_add`
  family). There is no devicetree property for it, and the NET_CONFIG Kconfig strings are
  documented as sample-grade, so they are not the provisioning path. SLAAC and DHCPv6
  exist in the tree and go unused.
- **Neighbor Discovery rides multicast**, and the nxp_enet driver's multicast hash
  filtering is on by default; bring-up must confirm ND traffic survives the hash, with
  disabling the filter as the escape hatch.
- **Link presence comes from hardware only**: DTR on CDC (today's behaviour), PHY carrier
  on Ethernet, always-up on bare UART (the Nucleo precedent). No synthetic timeouts or
  heartbeats are added.
- **The bench persona sits behind one compile-time switch** (something like
  `PGM_BENCH_PROFILE`) gating the fault profile and seed, the bench time scale, and the
  injected-fault Inhibit record. The modeling persona builds with the switch off and
  dead-strips the apparatus; it is the hardware-matrix target. Teensy 4.0 and 4.1 keep a
  bench-persona build from the same tree — a defconfig, not a code branch (ADR-0009).
- **The Bench Client grows explicit `udp6:` and `tcp6:` schemes** beside the existing
  forms. Host and port split on the last colon, so `udp6:fe80::1%en0:14550` parses; no
  bracket syntax is introduced. The scheme selects `AF_INET6`; existing IPv4 and serial
  forms parse unchanged. The `--help` epilog enumerates every accepted form with an
  example.
- **I2C and I3C do not enter the firmware**: no target among the supported boards needs
  them as the payload link, and the pinned Zephyr carries no I3C driver. Recorded on the
  issue rather than built.

## Testing Decisions

- The host suites stay as they are: the packed-message seam, board-agnostic, run once.
  A good test grades protocol behaviour, not the transport.
- Byte framing and junk-byte behaviour at the seam stay with the conformance work (#38);
  this spec does not re-litigate the parser.
- The verification bar is cross-compile (the matrix in the hardware-support spec) plus
  the existing host suites and the Python suite. No new bench hardware loops are required
  to call this done.

## Out of Scope

Concurrent transports; multi-client identity across simultaneous links; I2C; I3C; CAN
(named in ICD §18, not in this issue's menu); SLAAC and DHCPv6; a TCP server mode on the
device; transport-level failure injection (link flap, junk mid-stream — follow-up issue);
the bare-metal C port; Feather USB-host mode.

## Further Notes

- The glossary "Bench link" entry is revised to stop naming USB; ADR-0008 records
  one-link-at-build-time and ADR-0009 records the persona switch.
- The original ask ("A client should only need to communicate with a client over a single
  serial link") is read as: the device and one Client share exactly one link, whichever
  transport carries it. "Serial" stays an avoid-term in the docs.
- ICD §18 already anticipated the payload link moving across transports and treated junk
  bytes as expected traffic; this spec supplies the link layer, not the parser.
