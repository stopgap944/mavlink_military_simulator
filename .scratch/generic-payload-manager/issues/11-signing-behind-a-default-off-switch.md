# 11: Signing behind a default-off switch

**What to build:** Signing is one configuration change away without being required for interoperability
today, and it cannot be half-enabled in a way that strands the bench link.

**Blocked by:** 02 (Payload manager seam and the enumeration tracer).

**Status:** done — implemented and merged in 7c231fe; default-off signing switch owning outbound signing, the inbound drop rule and the timestamp units

- [x] A configuration switch defaults to off, with the device speaking unsigned as it does today.
- [x] Enabling it signs outbound dialect traffic on the connector.
- [x] The rule to drop unsigned inbound frames is tied to the same switch, so a receiver cannot silently
      discard the only traffic the bench produces.
- [x] The signing timestamp comes from the same monotonic clock the reports use, so there is one time
      source on the device.
- [x] The freshness window is chosen, not inherited: the library compares a counter against a limit whose
      comment claims a minute while the arithmetic only works out to a minute for one particular choice of tick,
      so the units fed to the signing timestamp are decided here and tested.
- [x] A timestamp starting near zero is proven not to be silently rejected by a peer whose counter starts at
      wall-clock time; the contract records the choice and the consequence.
- [x] Key distribution stays out of scope: no well-known bench key is invented and no assignment mechanism
      is assumed.
- [x] The bench host interoperates with the device in both switch positions.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on
by later tickets:

- **Signing timestamp units — chosen.** The signing timestamp is fed the same instance-monotonic
  microsecond clock that stamps `observation_time_usec`: every core entry point reloads
  `mavlink_signing_t.timestamp` from `now_usec` and never moves it backwards, while the library's
  per-packet increment keeps wire timestamps strictly rising within one clock reading. Consequence:
  the library's new-stream freshness check is `inbound + 60 * 100000 < local`, so on microsecond ticks
  the window is 6 seconds, not the minute its comment claims. Tested at both 7 s (rejected) and the
  exact 6 s edge (accepted).
- **Near-zero counter against a wall-clock peer.** The device's uptime counter is rejected outright by
  a wall-clock-microsecond peer — `OLD_TIMESTAMP` at the new-stream check — and the stream never
  establishes, so every later frame meets the same rejection: the link stays closed until the bases
  agree, and the rejection is diagnosable through `last_status`, never silent. Consequence for the
  contract: a bench peer must share the instance-monotonic basis (or signing stays off, the default);
  the device's own receiver is not stranded in the other direction, because the check only refuses
  frames older than its local clock.
- **Drop rule tied to the one switch.** `pm_config.signing_enabled` (off by default) both sets
  `MAVLINK_SIGNING_FLAG_SIGN_OUTGOING` and arms the inbound rule: while off every unsigned frame is
  accepted, while on only `SETUP_SIGNING` passes unsigned, and a dropped frame gets no answer. The
  rule lives in one place, `payload_manager_accept_unsigned`: `handle_message` enforces it and the
  board's parser consults it through `accept_unsigned_callback`. Not a second seam — a query on the
  same core, reachable from the host test.
- **Channel state is per translation unit in this mavlink.** `payload_manager_init` wires the core's
  view of `MAVLINK_COMM_0` so its pack calls sign; the board separately wires the parsing view
  (src/main.c `wire_signing`). The board layer holds only key material and parser wiring.
- **Key material is a placeholder.** `bench_secret_key` in the board layer is integrator-filled; no
  well-known bench key is invented and no assignment mechanism is assumed.
- **Bench interop both positions** is proven at the seam: unsigned round trip with the switch off,
  signed inbound answered and signed outbound verified through a wire round trip with it on. A live
  bench-link log stays board acceptance per the spec's Testing Decisions.
- **That live log now exists** (later in this branch, after ticket 13's captures):
  `bench-capture-signing-runA.log` with the switch raised shows 54 of 54 outbound frames signed and
  all 54 verified by a second implementation of the same construction, a signed `ARM` answered
  `COMPLETED / SUCCESS`, and an unsigned pull of the same report dropped without even a
  `COMMAND_ACK`. `SETUP_SIGNING` went through unsigned. Key is the unfilled all-zero
  `bench_secret_key`, so it proves the mechanism and not key distribution.
