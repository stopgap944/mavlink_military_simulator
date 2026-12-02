# 14: Interface document, handoff note, and the ADRs

**What to build:** The documents that outlive this branch. The payload's interface control document becomes
the contract a drone-side effort is built from, a short handoff note carries what only the next two sessions
need, and the decisions worth defending get recorded where a future maintainer will find them.

**Blocked by:** 13 (Bench-link verification).

**Status:** ready-for-agent

- [ ] The interface document names the pinned dialect by commit and by content hash, and gives the command
      that regenerates the headers.
- [ ] It carries the payload configuration table: identity, Functions, types, activation patterns,
      capability flags, labels, validity periods, pool capacity and burst size for all three types.
- [ ] It names the reverse-domain keys standing in for the private Function types, since the catalogue that
      would carry them is absent.
- [ ] It names the inhibit record identifiers, including the safe separation timer and link loss.
- [ ] It retains the arm-delay setting table as device data, with the delay itself defined here rather than
      by the dialect.
- [ ] It states the wire surface, including what is deliberately not sent.
- [ ] It states the time basis and the signing policy, including the warning about a signing timestamp
      starting far behind the peer's.
- [ ] It states the instance epoch persistence rule and what a client must reinstall after a restart.
- [ ] It lists every deliberate deviation from the dialect with its reason, so nobody repairs one by
      accident.
- [ ] The handoff note for the client and drone-server efforts is written as explicitly throwaway.
- [ ] The seven architecture decision records are written: the payload-owned manager with one component id
      per payload; the ESAD track below the connector; generating headers rather than vendoring them; Modes
      as Functions with per-Function arming; the catalogue being deliberately absent; signing off by
      default; and the bomb not being protective.
- [ ] The verification findings from the bench-link ticket are reflected in the contract.
- [ ] It states the request-message selector convention — which parameter selects the payload, which selects
      the Function, and what the wildcard value means — because the dialect fixes the fields but not their
      reading.
- [ ] It states the rule the heartbeat mirror follows when the Functions of a payload are in different states.
