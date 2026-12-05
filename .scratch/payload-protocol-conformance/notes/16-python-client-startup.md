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

## Post-pass rebuild (main checkout) and post-pass live run

**The first implementation was lost.** Ticket 16's client was built inside a
temporary agent worktree, and `python_client/` is gitignored
(`.gitignore:10`, deliberate since 9127439), so the implementation left with
that worktree. What survived in the main checkout was the old 100-line pymavlink
skeleton with the startup plan still a docstring. This is a rebuild of
`client_sim.py` in the main checkout against the post-pass board, with the
byte-level reference taken from
`.scratch/payload-protocol-conformance/bench_capture_base.py`
(`open_port`, `build`, `cmd_long`, the frame parser, and the port-name fallback
added there after macOS renumbered the node after a reflash). The rebuild
tracked the deliverable this time: `.gitignore` now reads `python_client/*`
plus `!python_client/client_sim.py`, so `client_sim.py` is committed while the
generated `mavlink_military.py` and the `.client_venv/` stay ignored.

**Link, this run.** Port `/dev/cu.usbmodem101` (the live node; the recorded
`/dev/cu.usbmodem21213101` is gone), termios raw + `B9600` as in the capture
scripts — the CDC-ACM link ignores the nominal baud. Identity `1/0` client,
`2/190` device. `client_sim.py` keeps the same fallback as the base harness:
take whatever `/dev/cu.usbmodem*` enumerated when the recorded name is absent.

**REQUEST_MESSAGE spare-parameter rule (learned the hard way).** A
`MAV_CMD_REQUEST_MESSAGE` carries ZERO in every unused parameter, parameter 5
included, and parameter 7 (Response target) at zero. The selector table in
`deps/mavlink-military/docs/en/services/generic_payload.md` § Querying and
Streaming Reports fixes parameters 5 and 6 at zero for a query and grants NaN
tolerance only to `MAV_CMD_SET_MESSAGE_INTERVAL` parameter 6;
`PAYLOAD_CATALOGUE_STATUS` is the exception because it carries its correlation
key in parameters 4 and 5. The firmware enforces this in
`lib/payload_manager/payload_manager.c`: `param_is_zero()` (:1563, "NaN is not
zero, so it fails here") guards parameters 5, 6 and 7 of a
`MAV_CMD_REQUEST_MESSAGE` in `handle_command_long()` (:2465-2467), and a query
with a NaN in a spare is answered `MAV_RESULT_DENIED` with nothing sent. The
bench harness shipped with exactly that bug and lost five wire claims to it;
pymavlink's habit of defaulting unused parameters to NaN is why this client
hand-packs every outbound frame and `--check` asserts the spares ride at 0.0.

**Cadence ceiling.** The device main loop sleeps 100 ms per tick
(`src/main.c`), so ~10 Hz per Function is the board's ceiling whatever rate a
client installs. The client reports measured against installed and never
asserts the installed rate was achieved.

**Dialect regenerated again for this pass.** `python_client/mavlink_military.py`
in the main checkout predated the dialect base swap, so it was regenerated with
the command above (pymavlink mavgen, wire 2.0, over the two pinned checkouts:
mavlink 4e2d89b8, mavlink-military 6375c34 — the pins
`scripts/generate_dialect.sh` verifies): 270 message types. `crc_extra` was
confirmed two ways, not by trusting the generator: every value agrees with the
generated C headers under `deps/generated/include` (`--check` runs this
cross-check), and the live run below decoded hundreds of real frames through
the module's decoder, which raises on any crc_extra mismatch (bad-byte counts
were backlog garbage only, ~27-58 bytes at port open, zero mid-run).

**Live run — post-pass firmware board, `/dev/cu.usbmodem101`.** `--check`
passes offline first. The board had a wildcard `PAYLOAD_STATE` stream rule left
installed by an earlier capture (it streamed 8 states per 2 s window before the
client installed anything), so the backlog was states, not silence; the client's
own install replaced that tuple and its removal at the end left the board quiet.
The single-unit store had already been spent by an earlier capture: the pool
query reads `remaining=0 capacity=1 state=51(EXHAUSTED)`, and the startup path
only queries and streams, so it did not matter.

```
== client_sim --check: offline encode/decode, no port
   270 message types in the vendored dialect; ... PAYLOAD_STATE=53101 crc_extra=149, COMMAND_LONG=76 crc_extra=152
   crc_extra agrees with the generated C headers for every shared message
   (seven pack/decode round-trips through the module, all ok)
   REQUEST_MESSAGE unused parameters ride at 0.0, parameter 5 included
== self-check passed
$ python3 client_sim.py --fallback-demo      # ladder 60 -> 50 -> 10 Hz
== opened /dev/cu.usbmodem101, drained 19 backlog frame(s): {'HEARTBEAT': 3, 'PAYLOAD_INHIBIT': 2, 'PAYLOAD_STATE': 14} (bad bytes: 27)
== device heartbeat seen: sys=2 comp=190 custom_mode=150 status=4
-- REQUEST_MESSAGE PAYLOAD_CATALOGUE_STATUS: 12 frame(s) in 2.0 s window
   PAYLOAD_CATALOGUE_STATUS manager_epoch=4 payloads=1 functions=2 state=60 req=0 sess=0
   COMMAND_ACK cmd=512 result=ACCEPTED tgt=(1,0)
-- REQUEST_MESSAGE COMPONENT_METADATA: COMMAND_ACK result=UNSUPPORTED (refusal accepted)
-- REQUEST_MESSAGE PAYLOAD_INFO (wildcard): 13 frame(s) in 2.0 s window
   PAYLOAD_INFO pl=11 fn=1 caps=0x1ff pattern=15 epoch=4 bomb/command-detonate
   PAYLOAD_INFO pl=11 fn=2 caps=0x3ff pattern=15 epoch=4 bomb/proximity
   catalogue built: 2 Function(s), payload 11, instance epoch 4
-- REQUEST_MESSAGE PAYLOAD_RESOURCE (wildcard): PAYLOAD_RESOURCE res=1 remaining=0 capacity=1 state=51
   pool reads: remaining 0 of capacity 1, state 51 (EXHAUSTED, as expected post-capture)
-- probe: PAYLOAD_OPERATION_REQUEST operation=NONE epoch=0 payload=11 function=1
   PAYLOAD_OPERATION_STATUS op=0 stage=90 result=51 req=1 sess=7 redep=0 curep=4
   probe answered stage=REJECTED result=UNSUPPORTED (success NOT expected); post-pass refusal as expected
-- epoch-0 ARM demo: payload=11 function=1
   PAYLOAD_OPERATION_STATUS op=15 stage=90 result=85 req=2 sess=7 redep=0 curep=4
   epoch-0 request refused STALE_INSTANCE as expected; current_instance_epoch=4
-- re-probe: operation=NONE epoch=4 (adopted): stage=90 result=51 redep=4 curep=4 -> not stale
-- SET_MESSAGE_INTERVAL PAYLOAD_STATE 16666 us (60 Hz): TEMPORARILY_REJECTED
   TEMPORARILY_REJECTED handled by the fallback ladder
-- SET_MESSAGE_INTERVAL PAYLOAD_STATE 20000 us (50 Hz): ACCEPTED
   fn 1: 40 PAYLOAD_STATE in 4.0 s -> 10.0 Hz (installed 50 Hz)
   fn 2: 40 PAYLOAD_STATE in 4.0 s -> 10.0 Hz (installed 50 Hz)
   measured vs installed reported, not asserted (100 ms main-loop tick caps ~10 Hz per Function)
-- remove rule (interval -1): COMMAND_ACK cmd=511 result=ACCEPTED tgt=(1,0)
== startup complete in 25.6 s: 27 client heartbeat(s) sent, bad bytes: 27
(exit code 0; the plain run without --fallback-demo completed the same chain in 23.9 s, 50 Hz ACCEPTED first try)
```

What this proves about this pass's answers: the probe is `REJECTED/UNSUPPORTED`
(the pre-pass `COMPLETED/SUCCESS` is gone), a deliberate epoch-0 request is
refused `STALE_INSTANCE`, and `TEMPORARILY_REJECTED` on an install is handled
live by the fallback ladder — 60 Hz over the 4-record wildcard inventory is
240 fps against the row's 200 fps budget, refused, and 50 Hz (200 fps, exactly
at budget: `>` refuses, `==` admits) is then accepted. Measured 10.0 Hz per
Function against 50 Hz installed, the board's tick, reported not asserted.

Observations against the firmware (reported, not fixed):

- An operation request naming a wildcard `function_id=0` is dropped silently:
  `handle_operation_request()` finds no Function 0 and returns without any
  status or ack (`lib/payload_manager/payload_manager.c:2911`). The client
  probes the first catalogued Function instead. Whether a wildcard operation
  target deserves an `INVALID_TARGET` refusal is a spec question, not a client
  bug.
- The `PAYLOAD_CATALOGUE_STATUS` answer echoes `request_id=0 session_id=0`
  although the client sent the correlation key 1/7 in parameters 4 and 5:
  the one-shot emit keeps the fields at zero by design, "no catalogue session
  exists here" (`payload_manager.c:1454`). The query is answered; the key does
  not ride back on the one-shot reading.
