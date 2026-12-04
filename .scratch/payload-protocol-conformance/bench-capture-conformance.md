# Bench capture - payload protocol conformance

Sitting: 2026-12-04. Branch `spec/payload-protocol-conformance`, tip `028072e`.
Board: Teensy 4.0 on `/dev/cu.usbmodem21213101`, device `sys 2 / comp 190`.
Bench Client identity: `sys 1 / comp 0` (the capture's second TIMESYNC probes from `sys 1 / comp 17`).
Host suites: `make test`, 23/23 green at this tip.

Scripts and logs in this directory:

| file | what it is |
| --- | --- |
| `bench_capture_base.py` | the harness: stdlib MAVLink v2 parser, hand-checked CRCs, decoders, labelled capture steps, PASS/FAIL claims, payload-table loader |
| `bench_capture_before_pc.py` | the pre-pass run recorded here |
| `bench-capture-before-prepass.log` | its log (exit 0, 19 claims, 0 failures) |
| `bench_capture_dropper_pc.py` | post-pass run A - dropper row |
| `bench_capture_bomb_pc.py` | post-pass run B - bomb row, modes `surface` and `cancel` |
| `bench-capture-dropper-rehearsal-prepass.log` | run A's script executed against the pre-pass image (dress rehearsal) |
| `bench-capture-bomb-rehearsal-prepass.log` | run B `surface` against the pre-pass image |
| `bench-capture-bomb-cancel-rehearsal-prepass.log` | run B `cancel` against the pre-pass image |

**Read this first:** the board could not be reflashed during this sitting - every
flash needs a press of the program button and nobody was at the bench - so the
only *new* capture is the pre-pass one. The two post-pass runs are written down
below with the exact commands, unrun.

---

## 1. The pre-pass run

Image: whatever was on the board when this sitting started (flashed in an earlier
sitting; not identified by commit from the bench, and this build has no reboot or
info path from the connector). Behaviour matches the pre-pass reference capture in
`.scratch/generic-payload-manager/bench-capture-bomb.md`, which is what the
predictions below were written against.

Build and flash of that image: `make teensy40` then
`teensy_loader_cli --mcu=imxrt1062 -v -w build/teensy40/zephyr/zephyr.hex` with a
press of the program button.

Capture:

```
python3 .scratch/payload-protocol-conformance/bench_capture_before_pc.py \
  > .scratch/payload-protocol-conformance/bench-capture-before-prepass.log 2>&1
```

28.3 s, 118 frames, exit 0. Ten of the nineteen claims are written as
`PREDICTION` - what the pre-pass image should look like if the pass's reading of
the dialect is right. All ten held; the other nine record the wire surface.

What a Client sees on this image (the baseline every post-pass claim is
measured against):

```
kinds: COMMAND_ACK 8, HEARTBEAT 27, PAYLOAD_CATALOGUE_STATUS 1, PAYLOAD_INFO 2,
       PAYLOAD_INHIBIT 4, PAYLOAD_OPERATION_STATUS 5, PAYLOAD_RESOURCE 3,
       PAYLOAD_STATE 66, TIMESYNC 2
operation stages: COMPLETED, REJECTED          (no CANCELLING, no EXECUTING)
STATUSTEXT: never
```

Labelled observations:

- `PAYLOAD_OPERATION_REQUEST` with `operation=NONE` (the probe): answered
  `COMPLETED / SUCCESS`, not refused.
- A request naming `instance_epoch=0` was accepted and executed; a bogus
  `instance_epoch=999999` was also accepted and echoed back as
  `requested_instance_epoch=999999`. There is no epoch check on this image at all.
- `PAYLOAD_STATE` does carry `change_source` and the change-requester pair, but
  `change_source=UNKNOWN` and the requester `(0,0)` on every frame, including the
  arm the Client caused.
- The `SELF_ACTIVATING` Function (`proximity`, `self_activation_delay_usec`
  5,000,000 on the row) armed and then sat in `ARMED` for 6 s with no request -
  0 unrequested state changes. It never acts on its own on this image.
- `REQUEST_MESSAGE PAYLOAD_STATE` naming function selector 99 - nothing on this
  row - answered `COMMAND_ACK result=0 (ACCEPTED)` and sent no state frame. A
  query naming something that does not exist is not `FAILED (4)` here.
- `SET_MESSAGE_INTERVAL PAYLOAD_STATE` with a fractional interval `100000.5 us`
  was accepted *and installed*: `PAYLOAD_STATE` then streamed at about 10 Hz
  (15 frames in 1.5 s) until removed with interval `-1`.
- `TIMESYNC` from `sys 1 comp 0`: reply arrives, **wire payload length 14 bytes**,
  `target_system=0 target_component=0`; a second request from `sys 1 comp 17`
  got the same unaddressed reply.
- `ACTIVATE command-detonate`: `REJECTED / WRONG_STATE` beside
  `PAYLOAD_RESOURCE ... rem=0 cap=1 state=EXHAUSTED`. The row's one-unit store
  was already spent at attach and nothing on this build refills it.
- A cancel of a request that already finished replays the recorded stage and
  echoes the cancel's own `request_time_usec`. A cancel of a request that never
  existed is silence. A cancel of a *refused* request replays the refusal
  (`REJECTED` twice for the same key - seen in the run B cancel rehearsal).
- An operation request for a function the row does not have (fn 3) is silence.
- `PAYLOAD_MEASUREMENT` never appeared: the spent store cannot open the safe
  separation window, so there is nothing to measure.
- The backlog at attach is real: the first read starts mid-frame. 98 bad/resync
  bytes, **all of them inside that opening burst, 0 after it** - the steady
  stream parses clean.
- The default `PAYLOAD_STATE` rate on this row is 500 ms (2 Hz, verified in a
  later run: eleven consecutive frames at 0.500 s spacing). That number is what
  the scripts' "nothing extra was scheduled" claims are measured against.

### Things that were not expected

- **The pre-pass TIMESYNC reply is 14 bytes, which the dialect this tree
  generates forbids.** `deps/generated/include/mavlink/v2.0/common/mavlink_msg_timesync.h`
  gives `TIMESYNC MIN_LEN 16, LEN 18, CRC_EXTRA 34`, so a frame built from this
  tree cannot be shorter than 16. The frame still passes the CRC check against
  `CRC_EXTRA 34` - which covers the whole field list, base and extension - so the
  field *set* matches and only the base/extension split moved: the pre-pass image
  was generated from an older revision of the same dialect. Consequence for the
  post-pass run: the tip reply sets `target_system=1`, so it cannot be shorter
  than 17 bytes. The harness prints the wire length, and that one number is the
  discriminator.
- **The device's TIMESYNC field convention is the reverse of the documented
  one.** `handle_timesync` (`lib/payload_manager/payload_manager.c:3637`) packs
  the client's `ts1` into the reply's `tc1` and its own clock into `ts1`;
  `common.xml` says a response mirrors `ts1` back unchanged in `ts1` and carries
  the responder's timestamp in `tc1`. Both images do this, so it is not a
  regression from this pass - but this pass is about conformance, and the capture
  shows it. Not claimed, not fixed here: flag for the next decision.
- The `change_source` field being present-but-always-UNKNOWN is a different
  starting point than "field missing". The post-pass change is `UNKNOWN` ->
  `FUNCTION` for the self-activation and `(0,0)` -> `(1,0)` for a client-caused
  change, not a field appearing.
- The fractional interval was not merely tolerated, it *scheduled work*: the
  accepted `100000.5 us` installed a real ~10 Hz rule. A `DENIED` post-pass
  therefore has to change the stream, not just the ack.
- That installed rule did not stay: it was still streaming at ~10 Hz in a run a
  couple of minutes later, and back to the 500 ms default two runs after that,
  with no command from the bench in between and no reset (`seq` ran unbroken
  across every attach: 2241 -> 2892 -> 3568). Whatever expires or evicts a
  `SET_MESSAGE_INTERVAL` rule on this image is not pinned down by this capture -
  but it means a post-pass "the refused install scheduled nothing" claim has to
  be read against the 500 ms default, not against silence.
- The spent store is the reason there is no `COMPLETED` lifecycle state, no
  `PAYLOAD_MEASUREMENT` and no in-flight cancellation in this capture. It is a
  board-state limit, not a firmware finding, and it is why run B needs two fresh
  boots.

---

## 2. The two post-pass runs that did not happen

Three button presses in total: the bomb row's store holds one unit and nothing
refills it but a fresh boot, so its self-activation test and its cancellation
test cannot share a boot.

### Run A - dropper row

Why this row: it is the only row that exercises the three lifetimes at once
(`release` MULTIPLE, `marker-light` CONTINUOUS with `activation_duration_usec`
2,000,000 / `stop_duration_usec` 1,500,000, `grapple` INDEFINITE with
`activation_duration_usec` 750,000), the overlapping rule installs, and the
over-subscribed refusal. No dropper Function declares `cancel_response_usec`, so
on this row the cancellation claim is the `UNSUPPORTED` refusal, not
`CANCELLING`.

```
ZEPHYR_BASE=$HOME/zephyrproject/zephyr ZEPHYR_TOOLCHAIN_VARIANT=zephyr \
ZEPHYR_SDK_INSTALL_DIR=$HOME/zephyr-sdk-1.0.1 \
  $HOME/zephyrproject/.venv/bin/west build -b teensy40 -d build/teensy40-dropper \
  --pristine=always -- -DCONFIG_PGM_PAYLOAD_DROPPER=y

teensy_loader_cli --mcu=imxrt1062 -v -w build/teensy40-dropper/zephyr/zephyr.hex
# -> press the program button when the loader waits for a program request

python3 .scratch/payload-protocol-conformance/bench_capture_dropper_pc.py \
  > .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log 2>&1
```

Measured against the pre-pass image: 50.6 s, 325 frames. Expect the
same length on the dropper image; exit 0 when every claim holds. Note the `--` before
`-DCONFIG_PGM_PAYLOAD_DROPPER=y`: without it `west` reads the define as another
source directory and the build fails.

### Run B - bomb row (two boots)

Why this row: it is the reference row - the pass must not move its wire surface -
and it is the only row with a Function declaring `cancel_response_usec`
(`command-detonate`, 500,000 us) and the only `SELF_ACTIVATING` Function
(`proximity`, 5,000,000 us).

```
make teensy40

teensy_loader_cli --mcu=imxrt1062 -v -w build/teensy40/zephyr/zephyr.hex
# -> press the program button

python3 .scratch/payload-protocol-conformance/bench_capture_bomb_pc.py surface \
  > .scratch/payload-protocol-conformance/bench-capture-bomb-runB-surface.log 2>&1
# ~25 s (measured against the pre-pass image): probe refusal, stale-epoch
# refusal, FAILED and DENIED command results, the TIMESYNC field change, the
# whole message set, then the self-activation of proximity (which spends the one
# store unit) and the measurement pull

teensy_loader_cli --mcu=imxrt1062 -v -w build/teensy40/zephyr/zephyr.hex
# -> press the program button again (the store only refills on a fresh boot)

python3 .scratch/payload-protocol-conformance/bench_capture_bomb_pc.py cancel \
  > .scratch/payload-protocol-conformance/bench-capture-bomb-runB-cancel.log 2>&1
# ~8 s (measured): ARM, then ACTIVATE and PAYLOAD_OPERATION_CANCEL in ONE
# host write
```

The cancel run sends request and cancel in a single `os.write` on purpose.
`activation_duration_usec` on that Function is 0, so the run closes on the first
device tick strictly later than the grant; the cancel has to be processed in the
same device millisecond as its request to be answered as a cancellation of a live
run. `bench_capture_bomb_pc.py cancel <delay_ms>` takes a delay argument to bias
the race the other way (e.g. `cancel 20`) if the burst version lands late.

---

## 3. What is not proven yet

Bluntly: **the pass's own behavior has never been seen on the wire.** Nothing
below is proven by anything in this directory; each line is a claim in a script
that has run only against the pre-pass image, where it fails by design.

Each of them does have a green host test against the model - `make test` is 23/23
at this tip, including `epoch_probe_refused`, `stale_instance_refused`,
`command_results`, `stream_rule_resolution`, `stream_capacity`,
`resend_recorded_status`, `indefinite_never_completes`,
`self_activating_function` and `state_change_source`. What is missing is the
other half of the contract: the frame on the wire, read by a Client that did not
write the firmware.

- The refusals as a Client actually reads them: `UNSUPPORTED` for
  `operation=NONE`, `STALE_INSTANCE` for an epoch-0 request naming the current
  epoch, and that a refusal executes nothing.
- `MAV_RESULT_TEMPORARILY_REJECTED` for an over-subscribed rule install, and that
  the refused install schedules nothing while rule A keeps streaming.
- `STATUSTEXT` at all. It has been seen zero times on any image captured in this
  sitting: the suspension and resumption notices are entirely unverified.
- `EXECUTING` on any stage at all - the pre-pass capture shows only `COMPLETED`
  and `REJECTED`.
- Measured grant-to-completion for `marker-light`: the 2 s start, the held
  `ACTIVE` window with renewal duty and nothing else in it, the 1.5 s stop with
  `DEACTIVATING`, and that a CONTINUOUS Function draws no `PAYLOAD_RESOURCE`.
- `grapple` (INDEFINITE) answering repeated `ACTIVATE` with success and never
  reporting a lifecycle `COMPLETED`, with a run length matching 750 ms.
- The rule registry's one-copy-per-interval. The pre-pass image double-streams
  when two rules overlap: 30 frames against 21 expected, minimum gap 0.000 s.
- `CANCELLING` followed by `CANCELLED` for a real in-flight Activation, `COMPLETED`
  never appearing for that request key, and the grant-to-cancelled span against
  the declared 500 ms bound. Nobody has watched that race yet on any build.
- The self-activation: an unrequested `PAYLOAD_STATE` change arriving about 5 s
  after the arm, naming `change_source=FUNCTION` with requester `(0,0)`, and
  spending the store.
- TIMESYNC naming its requester: `target_system=1, target_component=0` (and the
  `comp 17` variant), and the wire length moving from 14 bytes to 17 or more.
- A duplicate request replaying the recorded status with the *recorded* result
  time. On the pre-pass image the duplicate path exists but answers something
  else: repeating an `ACTIVATE` whose first answer was `REJECTED / WRONG_STATE`
  (with `result_time_usec=0` on that refusal) came back
  `stage=UNKNOWN result=DUPLICATE` stamped with the arrival time - not a replay
  of the recorded stage.

Also out of scope of these captures, and worth saying plainly: the signing switch
and the fault profile are both off in the flashed builds, so nothing here touches
signed-frame handling or a faulted Function; and there is no reboot path from the
connector, so a fresh-boot epoch and sequence-number restart has never been
observed from the bench either.

---

## 4. What the harness itself proves

Proven, by this sitting:

- It parses the device's CDC-ACM MAVLink v2 stream by hand and validates every
  frame's CRC against the `CRC_EXTRA` values resolved from
  `deps/generated/include/mavlink/v2.0` - the same headers the firmware is built
  against. A dialect that has moved shows up as a CRC failure and a resync, not a
  silent misread; that is how the 14-byte pre-pass TIMESYNC was pinned to an older
  dialect generation rather than a different field set.
- Steady-state parsing is clean across four attaches: 118, 325, 227 and 23
  frames, with 98, 40, 57 and 63 bad/resync bytes respectively and **every one of
  them inside the opening backlog burst - 0 after it in all four runs.** The junk
  is the attach boundary (the first read starts mid-frame), not the parser.
- Its expectations are not hard-coded. `load_row()` reads payload id, lifetimes
  and the duration fields straight out of `lib/payload_manager/payload_manager.c`,
  so the claims follow the table: change `activation_duration_usec` and the
  harness expects the new number without an edit.
- Four scripts ran to completion against the live board without crashing and
  reported claims rather than tracebacks: the pre-pass run (exit 0, 19/19 claims
  held) plus three dress rehearsals - `bomb surface` 4 of 15 held, `bomb cancel`
  3 of 8, `dropper` 6 of 32.
- Read those rehearsal failures in two kinds. Some are the pass's own intended
  changes, which the pre-pass image cannot satisfy - that is the point. The rest
  are wrong-row artifacts: the board runs the bomb row, so the dropper script's
  `grapple` (fn 3) requests get silence and everything downstream of them is
  empty. Neither kind says anything about the tip images, which is why the exit
  codes of the rehearsals are not results.

Not proven, and not what the harness is for:

- It is not the acceptance gate. It proves the tooling works; the pass is only
  accepted when run A and run B come back green against the tip images.
- Its claims are my reading of the spec. A green run means "the wire matches this
  reading", not "the spec is satisfied" - which is why every claim prints the
  frame it judged, verbatim, in the log.
- Timing claims are measured on the device's own clock (`observation_time_usec`,
  `result_time_usec`) with the host clock only for ordering, so a runaway device
  clock would show up as a wrong span, not a wrong ordering.
- `bench_time_scale` is 1.0 on both rows, so nothing in these logs is compressed
  time; the 5 s and 2 s waits in the scripts are real seconds.

---

## 5. Board state as left

Still running the pre-pass image - nothing was flashed in this sitting, because
that needs a button press. The port is idle; no loader and no capture script is
left running. To put the pass on the wire, run section 2.
