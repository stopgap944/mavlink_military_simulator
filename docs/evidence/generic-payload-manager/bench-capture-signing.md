# Bench capture — signing run (the last pending item)

Closes the final entry on the contract's pending-hardware list: interoperation with the
signing switch raised, which until now was proven only through the host seam.

- Device: Teensy 4.0, system id 2, component id 190, `/dev/cu.usbmodem21213101`.
- Build: integration branch tip `4de6a7f` plus `CONFIG_PGM_SIGNING_ENABLED=y`, payload type
  `PGM_PAYLOAD_BOMB`, fault profile off.
- Key: **thirty-two zero bytes**, because `bench_secret_key` (`src/main.c:103`) is left for the
  integrator to fill and this project invents no bench key. So this proves the wire mechanism,
  not key distribution, which stays out of scope (§15).
- Method: `docs/evidence/generic-payload-manager/bench_capture_signing.py`, standard library only. It
  implements the device's own construction rather than a specification's: a thirteen-byte block of
  link id, six-byte little-endian timestamp, then `SHA256(key32 ‖ STX..msgid ‖ payload ‖ crc2 ‖
  first seven bytes)` truncated to six, mirrored from `mavlink_sign_packet()` in the generated
  headers. Log: `bench-capture-signing-runA.log`.

| Observation | Evidence |
| --- | --- |
| Every outbound dialect frame is signed | 54 inbound frames, 54 with `incompat_flags & 0x01`, 0 unsigned |
| The signatures are right, checked by an independent implementation | **0 bad signatures** out of 54 |
| A signed host request is accepted and answered | `COMMAND_ACK` ×3, `PAYLOAD_INFO` ×2, `PAYLOAD_CATALOGUE_STATUS`, `PAYLOAD_OPERATION_STATUS` answering `ARM` with `COMPLETED / SUCCESS`, `PAYLOAD_STATE` ×30 |
| An unsigned frame other than `SETUP_SIGNING` is dropped without an answer | unsigned catalogue pull answered `False`; the identical pull signed answered `mepoch=1 pc=1 fc=2 state=UNAVAILABLE` |
| `SETUP_SIGNING` is accepted unsigned | sent unsigned with the zero key, and signed traffic worked from then on |
| Link loss still behaves as §5 says | the backlog opened carrying `iid=2 reason=COMMUNICATION state=CLEAR`, the observation that arrives once the host holds the port; no capture shows the record `ACTIVE`, because a host was always present to clear it |

## Findings

1. **The two failure modes separate cleanly.** If the host's signature computation were wrong the
   device would have dropped every request and the capture would show silence; if only the host's
   *verification* were wrong, answers would arrive but `bad signature` would count up. Neither
   happened, so the outbound direction, the inbound direction and the arithmetic are all confirmed
   against each other rather than against a document.
2. **A negative control needs a message that is never emitted on its own.** The first cut of this
   test pulled `PAYLOAD_STATE` and read the previous `ARM`'s late reports as an answer, which
   proved nothing about the drop rule. `PAYLOAD_CATALOGUE_STATUS` is never streamed and never
   changes, so a report of it inside the window can only be an answer. Worth remembering for the
   next capture written against this board.
3. **One frame at the open boundary failed its CRC** and was discarded before any rate was read —
   the same CDC backlog artefact the earlier runs recorded, not a signing fault.
