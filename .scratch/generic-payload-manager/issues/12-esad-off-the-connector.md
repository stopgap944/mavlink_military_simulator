# 12: ESAD off the connector

**What to build:** Generic payload traffic is the only thing on the connector, so a log of that link is a
true record of what a drone would see. The ESAD-specific detail drops below the payload's own boundary and
becomes observable, if at all, on a debug link.

**Blocked by:** 05 (Activation and the shared resource pool), 06 (Safe separation inhibit and its
countdown).

**Status:** ready-for-agent

- [ ] No ESAD-specific message appears on the connector during a full arm, fire and countdown cycle.
- [ ] The ESAD state module becomes device behaviour below the payload manager, observable on a debug link
      at most and removable without touching the contract.
- [ ] The board layer neither assembles nor decodes ESAD-specific frames on the connector.
- [ ] The assertions that proved the safe separation timing now live in the payload manager suite as the
      bomb's countdown cases.
- [ ] The superseded test file is gone rather than left compiling against behaviour no longer on the wire.
- [ ] The contract records this as a deliberate deviation, with the reason: the drone speaks one uniform
      protocol to any payload, while the arming hardware below keeps a comms spec its manufacturers will
      not replace.
