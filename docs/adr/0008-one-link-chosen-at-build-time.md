# 0008 — One link, chosen at build time

Date: 2026-12-08
Status: accepted

## Context

Issue #52 opened a menu of payload-link transports — Ethernet, UART, I2C, I3C — next to
the USB CDC link the bench stands on today, and issue #50 grew the board list under it.
The protocol models exactly one Client on the bench link; the Gateway, the component that
forwards across links, is "not used on the bench", and the dialect has no multi-client
identity story. A device serving several transports at once would answer to questions the
protocol cannot yet ask.

Meanwhile the byte plumbing lived inline in the application against Zephyr's UART API, so
each new wire meant rewriting the application rather than configuring it.

## Decision

- Exactly one transport is compiled into a firmware build: UART, USB CDC, or Ethernet —
  a Kconfig choice beside the payload-variant knobs, default set per board.
- A thin transport module (open, poll, read, write, link-present) sits between the wire
  and the composition root. The `payload_manager` core stays byte-free: zero I/O,
  message-level entry points, host-testable with no transport present.
- Link presence comes only from hardware that offers it: DTR on CDC, PHY carrier on
  Ethernet, always-up on bare UART (the Nucleo precedent). No synthetic timeouts or
  heartbeats stand in for a wire with no line state.
- Ethernet is UDP with a static IPv4 and a static IPv6 (applied through the Zephyr runtime
  API; the NET_CONFIG strings are sample-grade and are not the provisioning path). SLAAC
  and DHCPv6 exist in the tree and go unused.
- I2C and I3C do not enter the firmware: no supported board needs them as the payload
  link, and the pinned Zephyr carries no I3C driver.

## What this forecloses

- Concurrent links, until the protocol grows a multi-client or Gateway identity story for
  the bench.
- Hot-switching transports at runtime; a link change is a reflash, like a payload-variant
  change.
- "Serial" as a transport name in docs and UI strings; the glossary's Bench link entry now
  names the one direct link, whichever transport carries it.
- Invented link-loss heuristics on wires that offer no line state.
