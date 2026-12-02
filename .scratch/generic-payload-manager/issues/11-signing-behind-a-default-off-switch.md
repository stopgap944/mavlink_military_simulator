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
- [ ] The contract warns that on enabling, the timestamp must not start far behind the peer's, since a
      frame outside the window is dropped.
- [ ] Key distribution stays out of scope: no well-known bench key is invented and no assignment mechanism
      is assumed.
- [ ] The bench host interoperates with the device in both switch positions.
