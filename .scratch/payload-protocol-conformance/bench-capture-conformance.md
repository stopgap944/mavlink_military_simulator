# Bench capture - payload protocol conformance

Sitting: 2026-12-04. Branch `spec/payload-protocol-conformance`, tip `028072e`.
Board: Teensy 4.0 on `/dev/cu.usbmodem21213101`, device `sys 2 / comp 190`.
Bench Client identity: `sys 1 / comp 0` (the capture's second TIMESYNC probes from `sys 1 / comp 17`).
Host suites: `make test`, 23/23 green at this tip.

**Follow-up, 2026-12-04/05:** the two post-pass runs of section 2 were built and
flashed against tip `db12b82` and came back green: run A 34 claims / 0 failures,
run B 19 / 0 on the surface boot and 8 / 0 on the cancel boot, after a first
surface attempt whose 6 failures were all the harness and none of them the
device (section 2 says how). Section 3 resolves its not-yet-proven list line by
line against those logs. Note for the bench: macOS re-enumerated the CDC-ACM
node after the reflash - the post-pass logs ran on `/dev/cu.usbmodem101` - and
`bench_capture_base.py` now falls back to whatever `/dev/cu.usbmodem*` exists
instead of the recorded `/dev/cu.usbmodem21213101`.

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
| `bench-capture-dropper-runA.log` | run A against the post-pass dropper image - **green: 34 claims, 0 failures**, 360 frames over 50.6 s |
| `bench-capture-bomb-surface-runB.log` | run B `surface` first attempt - 19 claims, 6 failures, all six the harness (see section 2) |
| `bench-capture-bomb-surface-runB2.log` | run B `surface` after the harness fixes - **green: 19 claims, 0 failures** |
| `bench-capture-bomb-cancel-runB.log` | run B `cancel` after a fresh boot - **green: 8 claims, 0 failures** |

**Read this first:** the sitting of 2026-12-04 could not reflash the board - every
flash needs a press of the program button and nobody was at the bench - so its
only *new* capture was the pre-pass one, and the two post-pass runs were written
down below with the exact commands, unrun. The buttons have since been pressed:
section 2 now records those runs as run, green, against `db12b82` images.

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

## 2. The two post-pass runs - now run, and green

Three button presses were planned: the bomb row's store holds one unit and
nothing refills it but a fresh boot, so its self-activation test and its
cancellation test cannot share a boot. That rationale held on the bench - the
two run B logs come off two separate boots - and all three logs below were
taken against images built from `db12b82` on `spec/payload-protocol-conformance`.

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

Result, 2026-12-04 20:59: exit 0, **34 claims checked, 0 failures**, 360 frames
over 50.6 s - `bench-capture-dropper-runA.log`. The span matched the 50.6 s
measured against the pre-pass image; the frame count differs from the
rehearsal's 325 because that ran the dropper script against the bomb image,
where the fn 2 and fn 3 traffic is silence and the pass's refusals do not exist.
The `--` before `-DCONFIG_PGM_PAYLOAD_DROPPER=y` still
matters: without it `west` reads the define as another source directory and the
build fails.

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

Results. The log names that landed are not the planned ones: surface is
`bench-capture-bomb-surface-runB.log` (first attempt) and
`bench-capture-bomb-surface-runB2.log` (rerun), cancel is
`bench-capture-bomb-cancel-runB.log`. The cancel boot came first, 2026-12-04
21:35 after a fresh boot: exit 0, **8 claims checked, 0 failures**, 25 frames
over 7.5 s - `EXECUTING` then `CANCELLING` then `CANCELLED`, `COMPLETED` never
appearing for that key, both cancel answers echoing the cancel's own
request_time, grant-to-cancelled 0.101 s against the declared 500 ms bound. The
surface boot came back twice: the first attempt (21:08) checked 19 claims and
failed 6; after the harness fixes below, the rerun on 2026-12-05 08:25 (a fresh
boot, store full again) checked 19 and failed none - **19 claims, 0 failures**.

### The first surface attempt, and why all six failures were the harness's

None of the six was a firmware fault. Five were one harness bug seen five times:
`request_message` packed parameter 5 as NaN, and the selector table in
`deps/mavlink-military/docs/en/services/generic_payload.md` fixes a query's
unused parameters at zero - only `SET_MESSAGE_INTERVAL` may leave parameter 6 at
NaN, and `PAYLOAD_CATALOGUE_STATUS` is exempt because it carries its correlation
key in parameters 4 and 5. The firmware answered those queries
`MAV_RESULT_DENIED` for a malformed parameter, correctly, so the frames never
arrived: the two names-nothing `FAILED` claims (steps 3a, 3b) read `DENIED`
instead, the one-shot pulls lost `PAYLOAD_INFO`, `PAYLOAD_RESOURCE` and
`PAYLOAD_INHIBIT` (step 5), `PAYLOAD_MEASUREMENT` never came (step 6c), and the
message-set claim went missing exactly those two kinds. The sixth was a harness
anchoring bug: it took its timing anchor after the step that collected the arm
report, so it measured 3.003 s for a detection wait that was genuinely 5.005 s
on the wire - matching the row's `self_activation_delay_usec` of 5,000,000 the
whole time.

The fixes, all applied: `request_message` now packs `0.0` in all three run
scripts (`bench_capture_bomb_pc.py`, `bench_capture_dropper_pc.py`,
`bench_capture_before_pc.py`), the anchor is taken before the step, and a stale
comment in the `MAV_CMD_REQUEST_MESSAGE` branch of
`lib/payload_manager/payload_manager.c` - which told the reader a client may
leave any unused parameter at NaN - now reads against the selector table. State
it plainly: **the harness was wrong against the protocol; the device was right.**
The 23 green host suites did not see it because no host suite ever sent the
harness's exact frame, while `tests/test_command_results.c` asserts `FAILED` for
the names-nothing case with parameter 5 at zero - which is what the page wants -
and its sibling `test_request_message_nan_in_unused_parameter_is_denied` had
already pinned the very `DENIED` the harness walked into. The pre-pass firmware
tolerated NaN, which is why the latent harness bug only surfaced now.

---

## 3. What was not proven yet - the verdicts

Bluntly, as written on 2026-12-04: **the pass's own behavior had never been seen
on the wire.** Each line below is a claim in a script that had run only against
the pre-pass image, where it fails by design. Each of them does have a green
host test against the model - `make test` is 23/23 at this tip, including
`epoch_probe_refused`, `stale_instance_refused`, `command_results`,
`stream_rule_resolution`, `stream_capacity`, `resend_recorded_status`,
`indefinite_never_completes`, `self_activating_function` and
`state_change_source`. What was missing is the other half of the contract: the
frame on the wire, read by a Client that did not write the firmware. The three
green logs of section 2 - run A, run B2 surface, run B cancel - settle that half
for every line below except the `STATUSTEXT` one.

- The refusals as a Client actually reads them: `UNSUPPORTED` for
  `operation=NONE`, `STALE_INSTANCE` for an epoch-0 request naming the current
  epoch, and that a refusal executes nothing. - **shown**: run A step 1 and
  run B2 step 1 (`REJECTED` + `UNSUPPORTED` naming the epoch to adopt, no state,
  resource or inhibit beside the refusal); run A 2a/2b and run B2 2a/2b (an
  epoch-0 `ARM` refused `STALE_INSTANCE` with the current epoch named, the
  Function left DISARMED, the identical request `ACCEPTED` once the Client names
  the adopted epoch).
- `MAV_RESULT_TEMPORARILY_REJECTED` for an over-subscribed rule install, and that
  the refused install schedules nothing while rule A keeps streaming. -
  **shown**: run A 3e (`COMMAND_ACK cmd=511 result=1(TEMPORARILY_REJECTED)`) and
  3f (the already-installed rules still streaming afterwards, rule A at 8 copies
  in 3 s).
- `STATUSTEXT` at all. - **still host-only**: seen zero times, post-pass images
  included - all three logs print "STATUSTEXT: never seen". The over-budget case
  arrived as `TEMPORARILY_REJECTED` on an install, which is the documented
  refusal, but the schedule never went short of capacity, so no rule was
  suspended or resumed: the suspension and resumption notices remain
  `stream_capacity` suite evidence, waiting on a capture that pushes a schedule
  into suspension.
- `EXECUTING` on any stage at all - the pre-pass capture shows only `COMPLETED`
  and `REJECTED`. - **shown**: run A 4b, 5c, 5e, 7b and the cancel log C2.
- Measured grant-to-completion for `marker-light`: the 2 s start, the held
  `ACTIVE` window with renewal duty and nothing else in it, the 1.5 s stop with
  `DEACTIVATING`, and that a CONTINUOUS Function draws no `PAYLOAD_RESOURCE`. -
  **shown**: run A 5c (`ACCEPTED`/`UNKNOWN` then `EXECUTING`/`UNKNOWN` then
  `COMPLETED`/`SUCCESS`, device clock 2.002 s against the row's
  `activation_duration_usec` of 2,000,000), 5d (`ACTIVE` held 3 s with no
  request at all - renewal duty alone), 5e/5f (the stop answers
  `EXECUTING`/`UNKNOWN` rather than completing on arrival, `DEACTIVATING` on the
  wire, completion 1.502 s later against `stop_duration_usec`, landing `ARMED`,
  zero `PAYLOAD_RESOURCE` frames in the phase).
- `grapple` (INDEFINITE) answering repeated `ACTIVATE` with success and never
  reporting a lifecycle `COMPLETED`, with a run length matching 750 ms. -
  **shown**: run A 6.1/6.2 - two back-to-back runs of 0.801 s device clock
  (750 ms plus a 100 ms tick), both `COMPLETED`/`SUCCESS`, the lifecycle states
  seen for fn 3 only ever `ACTIVATING` and `ARMED`.
- The rule registry's one-copy-per-interval. The pre-pass image double-streams
  when two rules overlap: 30 frames against 21 expected, minimum gap 0.000 s. -
  **shown**: run A 3c/3d - wildcard plus narrow rule both at 400 ms, fn 2
  received 13 copies in 5 s, minimum gap 0.399 s, one schedule.
- `CANCELLING` followed by `CANCELLED` for a real in-flight Activation, `COMPLETED`
  never appearing for that request key, and the grant-to-cancelled span against
  the declared 500 ms bound. Nobody has watched that race yet on any build. -
  **shown**: cancel log C2/C3 - bomb `command-detonate`, the one shipped
  Function declaring `cancel_response_usec` (500 ms): `EXECUTING` then
  `CANCELLING` then `CANCELLED` for the same key, `COMPLETED` never, both cancel
  answers echoing the cancel's own request_time, grant-to-cancelled 0.101 s
  inside the bound. The single-write burst landed the race first try.
- The self-activation: an unrequested `PAYLOAD_STATE` change arriving about 5 s
  after the arm, naming `change_source=FUNCTION` with requester `(0,0)`, and
  spending the store. - **shown**: run B2 6b - fn 2 `ARMED`→`ACTIVATING`→
  `COMPLETED` with no request, 5.005 s from the arm report to the change against
  the row's `self_activation_delay_usec` of 5,000,000, `chg=FUNCTION
  chg_req=(0,0)`, the act spending the store with the pool reported beside it.
- TIMESYNC naming its requester: `target_system=1, target_component=0` (and the
  `comp 17` variant), and the wire length moving from 14 bytes to 17 or more. -
  **shown**: run B2 4a/4b - replies aimed at `(1,0)` and `(1,17)`, wire lengths
  17 and 18 bytes.
- A duplicate request replaying the recorded status with the *recorded* result
  time. On the pre-pass image the duplicate path exists but answers something
  else: repeating an `ACTIVATE` whose first answer was `REJECTED / WRONG_STATE`
  (with `result_time_usec=0` on that refusal) came back
  `stage=UNKNOWN result=DUPLICATE` stamped with the arrival time - not a replay
  of the recorded stage. - **shown**: run A 4c/4d - the Client lets the final
  status go, the identical repeat returns exactly one `COMPLETED`/`SUCCESS`
  under the original key carrying the recorded time (465922000 us on both sides,
  no duplicate pair, no second pool report).

Also out of scope of these captures, and worth saying plainly: the signing switch
and the fault profile are both off in the flashed builds - in the section 2
post-pass images as well - so nothing here touches signed-frame handling, and an
Activation ended `FAILED` + `FAULT` by a fault landing inside its interval still
has no wire witness and waits on a fault-image capture against this build; and
there is no reboot path from the connector, so a fresh-boot epoch and
sequence-number restart has never been observed from the bench either (a reflash
or a power pull is the boot).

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
- The four post-pass runs of section 2 also completed without a traceback and
  reported claims rather than exceptions - three green (34/0, 19/0, 8/0) and one
  (the first surface attempt) whose 6 failures were the harness's own, which the
  harness then proved by fixing: the corrected `request_message` and anchor came
  back 19/0 on the rerun without the firmware being touched.

Not proven, and not what the harness is for:

- It is not the acceptance gate. It proves the tooling works; the pass is only
  accepted when run A and run B come back green against the tip images. They
  have: 34/0, 19/0 and 8/0 at `db12b82`.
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

As of 2026-12-05: the board runs the post-pass default (bomb) image built from
`db12b82`, last flashed for the run B2 boot; the dropper image of run A was
flashed off it and back. The store is spent again - run B2's proximity act
spent the one unit - so the next self-activation or cancel capture needs a
fresh boot first. The port enumerates as `/dev/cu.usbmodem101` since the
reflash renumbered the CDC-ACM node, and `bench_capture_base.py` now takes
whatever `/dev/cu.usbmodem*` exists rather than the recorded
`/dev/cu.usbmodem21213101`. The port is idle; no loader and no capture script
is left running. The pass is on the wire: section 2 has the logs.
