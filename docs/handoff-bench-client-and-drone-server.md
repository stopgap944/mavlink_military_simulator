# Handoff — the Python bench client and the drone's payload-control server

**This note is throwaway.** It exists to start two efforts and is expected to be discarded once
they are running. The authority for everything in it is
`docs/interface-control-document.md` — the contract. If this note and the contract disagree, the
contract is right and this note is out of date.

The two efforts:

- **The Python bench client** — the bench host on the USB Bench link, driving the device the way
  a drone will and capturing the log the board acceptance is judged from.
- **The drone's payload-control server** — the real **Client**: it discovers Functions, installs
  reports and sends operation requests to the device, which is its own Payload Manager.

## What to read first

1. `docs/interface-control-document.md` — the contract: dialect pin and generation command, the
   configuration table for all three Payload types, the Private function keys, the inhibit record
   and measurement identifiers, the selector convention, the wire surface including what is
   deliberately not sent, the time and signing policy, the epoch rules, every deliberate deviation.
2. `GLOSSARY.md` — the vocabulary. The contract uses these words exactly: Payload Manager,
   Payload, Function, Mode, Client, Activation, Replenishment, Instance, Inhibit record, Stream
   rule, Renewal duty, Manager epoch, Safe separation timer, Fail-safe.
3. `docs/adr/` — the seven decisions worth defending, each with what it forecloses.
4. `tests/*.c` — the seam tests. They are executable examples of every request/response shape and
   of each refusal, and they are what the contract's "proven at the seam" claim points at.

## To get the Python side speaking

The dialect is pinned: library commit `6375c3447c08ee41efc4803d4533af6d64478c8c`, `military.xml`
git blob `f2398fd6aa7354c1e126bf2404cd69d93019ff56`. The device's C headers are generated from it
by `./scripts/generate_dialect.sh` and are not committed. **The installed client library does not
bundle the generated dialect**, so the Python effort needs generated dialect headers of its own
from the same pin — the script shows the `pymavlink` invocation to copy.

Device defaults a client meets on first contact: system 2, component 190, one Payload — the bomb,
`payload_id` 11, two vendor-defined single-use Functions (`command-detonate` 1, `proximity` 2),
one-unit pool, `heartbeat` at 1 Hz, no unsolicited reports beyond heartbeat until asked.

## The traps, in the order they will bite

- **Selector convention.** `MAV_CMD_REQUEST_MESSAGE`: param 2 = `payload_id`, param 3 =
  `function_id`, param 4 = the record selector. `MAV_CMD_SET_MESSAGE_INTERVAL`: param 2 carries the
  interval, so the three selectors sit one place later — 3, 4, 5. **`0` is a wildcard at every
  selector level**, and an unused selector may arrive as NaN, which reads as `0`.
- **Catalogue status says `UNAVAILABLE` with a zero manifest digest.** Take the documented
  fallback: enumerate with `PAYLOAD_INFO`. Do not treat the zero digest as a hash you have seen.
- **A live countdown needs a Stream rule.** Measurement values go out on request or on schedule
  only. Install `PAYLOAD_MEASUREMENT`; a one-shot pull gives you one reading, not a countdown.
- **Zero grants nothing.** At the end of the Safe separation window the countdown reads exactly
  `0.0` with the record still `ACTIVE` and the arm still refused. Readiness is a fresh report
  showing `CLEAR`, never a countdown that reached zero. Age every report from
  `observation_time_usec` and `valid_for_msec` on the instance-monotonic basis.
- **Payload-level records come once per advertising Function.** `PAYLOAD_RESOURCE`,
  `PAYLOAD_INHIBIT` and `PAYLOAD_MEASUREMENT` copies share one `report_sequence` per emission:
  deduplicate on (`inhibit_id`, `report_sequence`) and on resource id / measurement id likewise.
  Nothing is ever filed under Function selector 0.
- **`HEARTBEAT.custom_mode` is a convenience.** Where the Functions differ it shows the most
  advanced state. Per-Function state comes from `PAYLOAD_STATE`.
- **Reinstall your Stream rules after a restart.** Watch `PAYLOAD_CATALOGUE_STATUS.manager_epoch`:
  if it moved, the rules are gone. If it did not move, an instance-only restart left them alone.
  The `instance_epoch` moving says the Payload restarted, which is a different fact.
- **Signing is off by default.** If you turn it on, your timestamps must be microseconds on the
  same instance-monotonic basis, or the device rejects the stream outright with `OLD_TIMESTAMP` —
  the window is six seconds, not the minute the library comment claims, and a near-zero counter
  against a wall-clock peer never establishes at all.
- **Operation requests are answered by `PAYLOAD_OPERATION_STATUS`, never by a `COMMAND_ACK`.**
  Duplicate suppression keys on requester, session and request id, so a resend on a lossy link is
  safe — and an already-satisfied arm under a fresh key is accepted, not a duplicate.
- **Do not compare MAVLink packet `seq` across replays** of a fault run. It counts per channel for
  the life of the process and keeps running across a restart; replay equality is message kind and
  payload.

## What is not there yet

No catalogue document, component metadata exchange or file transfer; no events; no operator control
arbitration or control status; no typed profile traffic; no `PROTECTIVE` Function. Do not build a
client that waits for any of them. The bomb's two Functions report `VENDOR_DEFINED` and their
reverse-domain keys are named in the contract, not on the wire — recognise them from the document.

The board layer's acceptance is still open: the bench capture of the wire surface, the real reboot
dropping and restoring the link, and interoperation with a bench host in both signing positions.
The Python client is the thing that will produce that capture, so its log is evidence — see the
verification section of the contract for what it still has to show.
