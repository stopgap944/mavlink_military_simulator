# 11: Signing behind a default-off switch

**What to build:** Signing is one configuration change away without being required for interoperability
today, and it cannot be half-enabled in a way that strands the bench link.

**Blocked by:** 02 (Payload manager seam and the enumeration tracer).

**Status:** ready-for-agent

- [ ] A configuration switch defaults to off, with the device speaking unsigned as it does today.
- [ ] Enabling it signs outbound dialect traffic on the connector.
- [ ] The rule to drop unsigned inbound frames is tied to the same switch, so a receiver cannot silently
      discard the only traffic the bench produces.
- [ ] The signing timestamp comes from the same monotonic clock the reports use, so there is one time
      source on the device.
- [ ] The freshness window is chosen, not inherited: the library compares a counter against a limit whose
      comment claims a minute while the arithmetic only reaches a minute for one particular choice of tick,
      so the units fed to the signing timestamp are decided here and tested.
- [ ] A timestamp starting near zero is proven not to be silently rejected by a peer whose counter starts at
      wall-clock time; the contract records the choice and the consequence.
- [ ] Key distribution stays out of scope: no well-known bench key is invented and no assignment mechanism
      is assumed.
- [ ] The bench host interoperates with the device in both switch positions.
