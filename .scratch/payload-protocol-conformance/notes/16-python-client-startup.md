# Ticket 16 notes — the Python client's startup path runs

`python_client/` is gitignored (commit 9127439), so the deliverable itself is
untracked worktree material. This file is the record: what was built, how it
was regenerated, and the transcripts proving it.

## Deliverable

`python_client/client_sim.py` — stdlib-only Bench Client (no pymavlink at run
time; the vendored `mavlink_military.py` module needs only `struct`). The
startup comment block in the old skeleton is now code:

drain CDC backlog -> heartbeat greeting, wait for device heartbeat ->
REQUEST_MESSAGE(PAYLOAD_CATALOGUE_STATUS) -> REQUEST_MESSAGE(COMPONENT_METADATA)
refuse-or-silence -> REQUEST_MESSAGE(PAYLOAD_INFO) catalogue build ->
operation-NONE probe (success NOT expected; adopt `current_instance_epoch`) ->
named-epoch re-probe (must not be STALE_INSTANCE) ->
SET_MESSAGE_INTERVAL(PAYLOAD_STATE) 50 Hz with TEMPORARILY_REJECTED fallback to
10 Hz -> rate measurement -> rule removal. Runs unattended, every wait bounded,
exit code 0 = whole startup completed. `--check` runs an offline encode/decode
self-check with no port.

## Link settled from the capture scripts, not the skeleton comment

- Port `/dev/cu.usbmodem21213101` and termios `B9600` — both from `PORT` and
  `open_port()` in `.scratch/generic-payload-manager/bench_capture.py` (the
  CDC-ACM link ignores the nominal baud; B9600 is what the sibling scripts
  set). The skeleton's `/dev/tty.usbmodem21213401:115200` matched neither.
- Identity `1/0` client, `2/190` device, per the guide §1.

## Dialect regeneration

```
stage=$(mktemp -d)
cp deps/mavlink/message_definitions/v1.0/*.xml "$stage"/
cp deps/mavlink-military/military.xml "$stage"/
PYMAVLINK_PYTHON=/opt/homebrew/Caskroom/miniconda/base/bin/python \
  "$PYMAVLINK_PYTHON" -m pymavlink.tools.mavgen \
    --lang=Python --wire-protocol=2.0 \
    --output=python_client/mavlink_military "$stage/military.xml"
```

270 message types, from the two pinned checkouts (mavlink 4e2d89b8,
mavlink-military 6375c34) — the same pins `scripts/generate_dialect.sh`
verifies. Old (hand-carried) vs regenerated: same 270 ids, same `crc_extra`
values, same field layouts; the diff is confined to generator preamble code.
The regenerated module carries the Events family (`EVENT` 410) and the
Component-Information family (`COMPONENT_INFORMATION` 395,
`COMPONENT_METADATA` 397) — expressible, still unimplemented, matching the
spec's Out of Scope.

Offline round-trip (`client_sim.py --check`): HEARTBEAT, COMMAND_LONG x2,
PAYLOAD_OPERATION_REQUEST all pack and parse back through CRC-validated
decoding; all nine messages the client names exist in the dialect.

## Live run — PRE-PASS firmware board (/dev/cu.usbmodem21213101)

The board runs the pre-pass image, so this proves the client completes
end-to-end, NOT this pass's wire answers. Transcript:

```
== drained 43 backlog frame(s) on open
== device heartbeat seen: sys=2 comp=190 status=4
-- REQUEST_MESSAGE PAYLOAD_CATALOGUE_STATUS: 4 frame(s) in 2.0 s window
   manager_epoch=1 payloads=1 functions=2 state=UNAVAILABLE
-- REQUEST_MESSAGE COMPONENT_METADATA: 3 frame(s) in 2.0 s window
   component metadata answer: UNSUPPORTED
-- REQUEST_MESSAGE PAYLOAD_INFO (wildcard): 5 frame(s) in 2.0 s window
   fn 1: payload=11 caps=0x1ff pattern=15 epoch=1 bomb/command-detonate
   fn 2: payload=11 caps=0x3ff pattern=15 epoch=1 bomb/proximity
   catalogue built: 2 Function(s), payload 11, instance epoch 1 adopted
-- probe: PAYLOAD_OPERATION_REQUEST operation=NONE epoch=0: 3 frame(s) in 2.0 s window
   probe answered stage=COMPLETED result=SUCCESS (success NOT expected); current_instance_epoch=1
   COMPLETED probe: pre-pass firmware answer, accepted without expectation
-- re-probe: operation=NONE epoch=1 (adopted): 3 frame(s) in 2.0 s window
   named-epoch request result=SUCCESS -> not stale: Instance named correctly
-- SET_MESSAGE_INTERVAL PAYLOAD_STATE 20000 us (50 Hz): 41 frame(s) in 2.0 s window
   50 Hz: ACCEPTED
   fn 1: 40 PAYLOAD_STATE in 4.0 s -> 10.0 Hz (installed 50.0 Hz)
   fn 2: 40 PAYLOAD_STATE in 4.0 s -> 10.0 Hz (installed 50.0 Hz)
   reports at installed rate: NO (the device main loop ticks at 100 ms,
     so the board cannot emit faster than ~10 Hz per Function)
-- remove rule (interval -1): 2 frame(s) in 1.0 s window
== startup complete: 20 heartbeats sent
```

What differed because the board is pre-pass:

- The probe answered `COMPLETED/SUCCESS` (the old answer). The client does not
  read success from it; it branches on the answer and the post-pass
  `REJECTED/UNSUPPORTED` path is written and labelled.
- 50 Hz was `ACCEPTED`, not refused — the pre-pass firmware has no link budget.
  The `TEMPORARILY_REJECTED` branch was proven offline instead: a synthetic
  `COMMAND_ACK(command=511, result=1)` encodes, decodes through the regenerated
  module, and drives the client's fallback trigger to 10 Hz (10 Hz x the 4-record
  worst-case wildcard inventory = 40 fps of the 200 fps bench budget).
- COMPONENT_METADATA answered `COMMAND_ACK result=UNSUPPORTED` — a refusal, not
  silence (unknown request ids fall through `pm_report_route_for`,
  payload_manager.c). The client accepts refusal or silence with bounded waits;
  it never hung on the metadata message.
- Cadence ceiling: `src/main.c` sleeps 100 ms per tick (pre- and post-pass), so
  no stream rule exceeds ~10 Hz per Function on this board whatever rate is
  installed; the client reports measured vs installed rather than asserting.

The integration capture pass should re-run `python3 client_sim.py` against the
post-pass image and expect: probe `REJECTED/UNSUPPORTED`, a deliberate epoch-0
request refused `STALE_INSTANCE`, and (once a budget-exceeding install is tried)
`TEMPORARILY_REJECTED` handled by the 10 Hz fallback.
