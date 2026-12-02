# 02: Payload manager seam and the enumeration tracer

**What to build:** Over the bench link, a client asks a simulated bomb payload what it offers and gets a
complete answer: every Function it has, what each one is, what it accepts, and a fresh state report on
request. This stands up the single seam everything else is tested through — a payload manager core with
configuration and an injected clock going in, inbound messages coming in, and outbound messages coming
out — and reduces the board layer to serial, led, periodic poll, reboot and storage.

**Blocked by:** 01 (Reproducible dialect, build green again).

**Status:** ready-for-agent

- [ ] The payload manager core owns all protocol behaviour; the board layer assembles and transmits
      frames but decides nothing.
- [ ] A host-compiled check-macro test suite for the core runs as part of the build, in the style of the
      existing state-module tests, with the clock supplied by the test.
- [ ] The payload config table exists and is populated for one type: the bomb, presenting two
      vendor-defined Functions — command-detonate and proximity — each single-use, each advertising arm,
      disarm, activate, deactivate, reset, self-test and resource, with display labels, a validity period
      and a one-unit resource pool.
- [ ] Any Function that can report active, or whose discrete activation can be stopped while it runs,
      advertises the deactivate capability, which the dialect requires so a client can always make it safe
      or stop it from payload info alone.
- [ ] A wildcard payload info request returns one info record per Function, each carrying numeric
      identity, function type, activation pattern, capability flags and display label.
- [ ] A request naming a specific Function returns that record; a selector naming no Function this
      payload has returns nothing rather than a fabricated record.
- [ ] Catalogue status reports the expected payload and Function counts, catalogue state unavailable, and
      an unfilled manifest digest.
- [ ] A request-message command for a specific report returns exactly one fresh copy of it.
- [ ] Heartbeat keeps its generic type, invalid autopilot and active state, with custom mode mirroring
      activation state as a convenience for a generic ground station.
- [ ] Reports carry the instance-monotonic time basis, and time synchronisation traffic is handled so a
      client can compute report ages without a real-time clock on the device.
- [ ] The ESAD-specific messages remain on the connector in this ticket; they are retired later, once the
      generic path proves the behaviour they used to show.
