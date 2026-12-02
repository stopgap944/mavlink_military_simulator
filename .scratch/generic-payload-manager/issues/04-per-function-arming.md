# 04: Per-Function arming

**What to build:** Arming belongs to a Function, not to the payload. An operator arms command-detonate and
proximity stays disarmed, and moving the operator's selection between Modes sends nothing at all to the
payload. Requests are answered the way the protocol defines, with duplicates suppressed so a resend on a
lossy link cannot double-answer.

**Blocked by:** 02 (Payload manager seam and the enumeration tracer).

**Status:** ready-for-agent

- [ ] An arm addressed to one Function changes only that Function; the other Function's state report is
      unchanged.
- [ ] Each Function reports its own position on the activation ladder; there is no payload-level or
      mirrored arming state.
- [ ] Changing which Function an operator input drives produces no outbound message.
- [ ] An activation attempted against a disarmed Function is refused with a wrong-state result.
- [ ] A repeated request carrying the same requester, session and request key is answered as a duplicate
      and does not re-run the operation.
- [ ] An arm that is already satisfied, arriving under a fresh request key, is accepted rather than
      reported as a duplicate.
- [ ] A cancellation is accepted and answered.
- [ ] Operation requests are answered with operation status echoing the correlation keys, never with a
      command acknowledgement.
- [ ] A generic operation the addressed Function does not advertise is answered unsupported.
- [ ] Where the two Functions are in different states, the heartbeat mirror follows a documented rule,
      and that rule is written into the contract so a viewer is not guessing.
