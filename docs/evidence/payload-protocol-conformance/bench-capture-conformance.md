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

**Follow-up, 2026-12-05 (the fault image and the suspension):** the two claims the first round left on
the host suites are on the wire. `bench-capture-fault-runK.log` ends an Activation `FAILED` + `FAULT`
0.501 s into its run, with `health=FAULT` on the Function's own report and the fault record beside it,
and the Instance epoch moving 83 -> 84 across the Fail-safe restart: 9 claims, 0 failures.
`bench-capture-suspend-runC.log` puts both capacity notices on the wire - `WARNING`(4) `payload stream
rule suspended` and `INFO`(6) `payload stream rule resumed`, each riding its own command's ACK batch:
13 claims, 0 failures. Section 5 records both runs, their images and build commands, and the failed
attempts in front of each with the real cause of each. `make test` is 24 suites at this tip - the
`invalid_target_refused` suite came in with 0228bac - and both of these images refuse a `function_id` of
0 with `INVALID_TARGET`, which the first round's images never had to answer.

**Follow-up, 2026-12-09 (the paced CDC link, #56):** the section 7 operational
note about the truncated burst is closed. `d60cdcf` set `hw-flow-control` on the
CDC devicetree nodes so the driver's `poll_out` waits for ring space instead of
discarding, and `bench-capture-conformance-round-runC.log` re-ran the full
conformance round on a fresh bomb-row boot at tip `d1aad4c`: 24 claims, 0
failures, 216 frames over 44.77 s, **0 bad/resync bytes anywhere in the log**.
The catalogue `BurstReadFile` came back whole - ACK plus five data frames, the
last carrying `burst_complete`, spaced ~3 ms apart on the wire - with no
`ReadFile` fallback and the document CRC matching both authorities. The
runA/runB signature (ACK + 3 frames + 197 bad bytes) no longer appears. The
run spent the boot's one store unit (fresh path); the board was then reflashed
with the dropper row for the report-toggle witness in
`docs/evidence/client-sim/2026-12-09-witnessC-report-toggles.md`, and is left
running that image, epoch 1, nothing installed.

**Follow-up, 2026-12-07 (the #33-#36 conformance round):** the served catalogue,
the Events interface, the FTP read side and step-5 inertness are on the wire,
against a fresh bomb-row tip `eacaadb`. Section 7 records the two runs - a first
that caught the live Activation and its `activation_completed` EVENT and named a
bench transport limit, and the green one: 21 claims, 0 failures. It also records
the harness repair the evidence-directory move had silently broken.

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
| `bench_capture_fault_pc.py` | the fault capture - dropper row on the Fail-safe image, shooting a grapple start until the strike lands inside it |
| `bench-capture-fault-runA.log`, `-runB.log`, `-runC.log` | the warm-restart build (`sys_reboot`): the strike's frames die in the CDC buffer, 8 / 3 / 3 failures |
| `bench-capture-fault-runD.log` | the `RESTART_INSTANCE_ONLY` build - the whole trio arrives, then a harness `TypeError` ends the log |
| `bench-capture-fault-runE.log`, `-runF.log` | a reused probe request id replays a recorded refusal, so the driver aims at an epoch the device has left behind: 5 failures, then a `KeyError` |
| `bench-capture-fault-runG.log`, `-runH.log` | the ideal-multiple strike prediction drifts as each restart adds its own overhead: 1 and 4 failures |
| `bench-capture-fault-runJ.log` | the strike lands inside the grant's own tick, and a claim that demanded `EXECUTING` calls that a miss: 1 failure |
| `bench-capture-fault-runK.log` | **green: 9 claims, 0 failures**, 160 frames over 24.85 s - the fault-ended Activation |
| `bench_capture_suspend_pc.py` | the suspension capture - dropper row, three rules against the row's 6 fps budget |
| `bench-capture-suspend-runA.log` | first attempt - 13 claims, 3 failures, all three claim windows drawn around the wrong frames |
| `bench-capture-suspend-runB.log` | the same script with the windows moved onto the frames they judge - **green: 13 claims, 0 failures** |
| `bench-capture-suspend-runC.log` | **green: 13 claims, 0 failures**, 83 frames over 18.79 s - the capture of record for the suspension and resumption texts; its header line names the wrong image, the fault-capable one, because the driver's header string predated the reflash |
| `bench-capture-suspend-runD.log` | **green: 13 claims, 0 failures** - the same capture repeated on the short-capacity build with the header string corrected, so a reader gets a log whose own header matches the image: epoch 1, no `FAULT` frame |
| `bench_capture_conformance_round_pc.py` | the #33-#36 conformance round - catalogue boot surface, Events, FTP read side, step-5 inertness; drives FTP and `REQUEST_EVENT` by hand and adapts to a spent store |
| `bench-capture-conformance-round-runA.log` | first attempt - 23 claims, 5 failures: one claim window too short, four chained off one bench transport limit (section 7) |
| `bench-capture-conformance-round-runB.log` | after the window fix and the client's `ReadFile` fallback - **green: 21 claims, 0 failures**, 188 frames over 46.14 s |
| `bench-capture-conformance-round-runC.log` | the #56 re-capture on the paced CDC link at `d1aad4c` - **green: 24 claims, 0 failures**, 216 frames over 44.77 s, 0 bad/resync bytes; the full-document burst arrives whole (`burst_complete`, no fallback) |

**Read this first:** the sitting of 2026-12-04 could not reflash the board - every
flash needs the program button pressed and nobody was at the bench - so its
only *new* capture was the pre-pass one, and the two post-pass runs were written
down below with the exact commands, unrun. The buttons have since been pressed:
section 2 now records those runs as run, green, against `db12b82` images.
Section 5 records the round of 2026-12-05 that settled the last two claims that
file had left on the host suites - the fault-ended Activation and the capacity
suspension texts - and with them the bench's flash procedure, stated once there:
**one** press of the program button puts the Teensy into the bootloader (a
double-press is not needed and never was) and the loader then programs. A
self-booting loader starts the app itself - `teensy_loader_cli` 2.3 prints
"Booting" and exits 0 with the app running - and a **second** press is only
needed when the loader does not self-boot.

---

## 1. The pre-pass run

Image: whatever was on the board when this sitting started (flashed in an earlier
sitting; not identified by commit from the bench, and this build has no reboot or
info path from the connector). Behaviour matches the pre-pass reference capture in
`docs/evidence/generic-payload-manager/bench-capture-bomb.md`, which is what the
predictions below were written against.

Build and flash of that image: `make teensy40` then
`teensy_loader_cli --mcu=imxrt1062 -v -w build/teensy40/zephyr/zephyr.hex`, with one press of the
program button to put the board in the bootloader and another to start the app once the loader
reports done (§5 has the procedure; the loader used then did not self-boot).

Capture:

```
python3 docs/evidence/payload-protocol-conformance/bench_capture_before_pc.py \
  > docs/evidence/payload-protocol-conformance/bench-capture-before-prepass.log 2>&1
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

Three flashes were planned (each one two presses of the program button with the loader then in
use - §5): the bomb row's store holds
one unit and nothing refills it but a fresh boot, so its self-activation test and its cancellation test
cannot share a boot. That rationale held on the bench - the two run B logs come off two separate boots -
and all three logs below were taken against images built from `db12b82` on
`spec/payload-protocol-conformance`.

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
# -> one press of the program button puts the board in the bootloader (no double-press);
#    the loader programs; a second press starts the app, because the loader cannot
#    soft-reboot on macOS ("Soft reboot is not implemented for OSX")

python3 docs/evidence/payload-protocol-conformance/bench_capture_dropper_pc.py \
  > docs/evidence/payload-protocol-conformance/bench-capture-dropper-runA.log 2>&1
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
# -> one press into the bootloader, program, second press to start the app

python3 docs/evidence/payload-protocol-conformance/bench_capture_bomb_pc.py surface \
  > docs/evidence/payload-protocol-conformance/bench-capture-bomb-runB-surface.log 2>&1
# ~25 s (measured against the pre-pass image): probe refusal, stale-epoch
# refusal, FAILED and DENIED command results, the TIMESYNC field change, the
# whole message set, then the self-activation of proximity (which spends the one
# store unit) and the measurement pull

teensy_loader_cli --mcu=imxrt1062 -v -w build/teensy40/zephyr/zephyr.hex
# -> same two presses (the store only refills on a fresh boot)

python3 docs/evidence/payload-protocol-conformance/bench_capture_bomb_pc.py cancel \
  > docs/evidence/payload-protocol-conformance/bench-capture-bomb-runB-cancel.log 2>&1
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
for every line below except the `STATUSTEXT` one; the two green logs of section 5
settle that one and the fault-ended Activation named at the end of this section.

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
- `STATUSTEXT` at all. - **shown, in section 5**: as written on 2026-12-04 it was
  still host-only, seen zero times - all three of that round's logs print
  "STATUSTEXT: never seen", because the over-budget case arrived as
  `TEMPORARILY_REJECTED` on an install and the schedule never went short of
  capacity. `bench-capture-suspend-runC.log` pushes a live schedule into
  suspension and shows both notices on the wire: `sev=4 'payload stream rule
  suspended'` and `sev=6 'payload stream rule resumed'`, each riding the ACK
  batch of the command that caused it (steps 4a/4b and 5a/5b, section 5).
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

Also out of scope of the section 2 captures, and worth saying plainly: the
signing switch and the fault profile are both off in those flashed builds, so
nothing there touches signed-frame handling, and an Activation ended `FAILED` +
`FAULT` by a fault landing inside its interval had no wire witness then - it has
one now, `bench-capture-fault-runK.log` in section 5. Section 5 also witnesses an
Instance restart from the connector side (epoch 83 -> 84, link and stream rules
surviving it). What is still unwitnessed is a *fresh-boot* epoch and
sequence-number restart read from the connector: the fault build's Fail-safe
restart is Instance-only, and `runC`'s epoch 1 only records that the board had
just booted, not what a Client sees across that kind of restart.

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
- The two drivers of section 5 did the same, and their ten failing logs read
  the same way: two crashes of the driver over its own data structures (`runD`'s
  `TypeError`, `runF`'s `KeyError`), one reused request id replaying a recorded
  refusal (`runE`), one strike schedule that drifted (`runG`, `runH`), one claim
  that demanded a stage a 100 ms tick could not show (`runJ`), and three claims
  whose windows sat around the wrong frames (suspension `runA`). Each fix was
  made in the script; the firmware was not touched between the failing run and
  the green one, which is the same proof section 2 made of `request_message`.

Not proven, and not what the harness is for:

- It is not the acceptance gate. It proves the tooling works; the pass is only
  accepted when run A and run B come back green against the tip images. They
  have: 34/0, 19/0 and 8/0 at `db12b82`, and the two follow-ups of section 5 came
  back 9/0 and 13/0 at this tip.
- Its claims are my reading of the spec. A green run means "the wire matches this
  reading", not "the spec is satisfied" - which is why every claim prints the
  frame it judged, verbatim, in the log.
- Timing claims are measured on the device's own clock (`observation_time_usec`,
  `result_time_usec`) with the host clock only for ordering, so a runaway device
  clock would show up as a wrong span, not a wrong ordering.
- `bench_time_scale` is 1.0 on both rows, so nothing in these logs is compressed
  time; the 5 s and 2 s waits in the scripts are real seconds.

---

## 5. The fault image and the suspension - the round of 2026-12-05

Two claims were left on the host suites by the round above: an Activation ended
`FAILED` + `FAULT` by a fault landing inside its interval, and the capacity
suspension and resumption texts. Both are on the wire now. This section records
the two green runs, the flash procedure the bench actually uses, the failing
attempts in front of each green with the real cause of each, and one device
property a Client should know.

### The flash procedure on this bench

**One press of the program button puts the Teensy into the bootloader.** A
double-press is not needed and never was. The loader then programs -
`teensy_loader_cli --mcu=imxrt1062 -v -w <hex>`. Whether a **second press** is
needed after it depends on the loader version. A self-booting loader starts the
app itself and no press follows: `teensy_loader_cli` 2.3 prints "Booting" and
exits 0 with the app running (observed 2026-12-09,
`docs/evidence/client-sim/2026-12-09-witnessC-report-toggles.md`). The bench's
one non-self-booting observation is 2026-12-05, loader version not recorded:
that loader printed "Soft reboot is not implemented for OSX" and left the board
in the bootloader until a second press started the app. So a flash is one press
and the programming run, plus a second press only when the loader does not
self-boot - never a double-tap.

### Run K - a fault ending an Activation, on the wire

```
west build -b teensy40 -d build/teensy40-fault --pristine=always -- \
  -DCONFIG_PGM_PAYLOAD_DROPPER=y -DCONFIG_PGM_FAULT_PROFILE=2 \
  -DCONFIG_PGM_RESTART_INSTANCE_ONLY=y
teensy_loader_cli --mcu=imxrt1062 -v -w build/teensy40-fault/zephyr/zephyr.hex
# -> one press into the bootloader, program, second press to start the app

python3 docs/evidence/payload-protocol-conformance/bench_capture_fault_pc.py \
  > docs/evidence/payload-protocol-conformance/bench-capture-fault-runK.log 2>&1
```

Result, 2026-12-05: exit 0, **9 claims checked, 0 failures**, 160 frames over
24.85 s, 49 bad/resync bytes all inside the opening backlog burst and 0 after it.
What the wire shows, against the step labels in the log:

- `probe: operation=NONE` - the probe answered `REJECTED / UNSUPPORTED` naming the
  epoch to adopt (`curep=82`); the probe after the strike answers `curep=84`,
  logged "epoch 83 -> 84, device clock 1404.159 s". The Fail-safe restarted the
  payload and the link survived it: the 24 heartbeats of the capture run 1.001 s
  to 1.011 s apart straight through the restart.
- `ACTIVATE naming function_id 0 (the INVALID_TARGET fix)` - `stage=REJECTED
  result=INVALID_TARGET fn=0`, the first wire witness of the 0228bac refusal on
  this image.
- the second `ARM grapple (fn 3)` step - the first one arms under epoch 82 and
  completes, then a strike moves the Instance and the next start comes back
  `STALE_INSTANCE`, so the driver re-arms; under epoch 83 it fires 18 short starts
  at the grapple's 0.75 s `ACTIVATING` run and shot 18 is still in flight when the
  Instance strikes: `ACCEPTED` at device 1403.249 s, `EXECUTING` on the following
  tick, then `stage=FAILED result=FAULT` under that same request key
  (`req=766438912`) 0.501 s after the grant, at device 1403.750 s. `health=FAULT`
  arrives on the Function's own `PAYLOAD_STATE` at that same instant - the log
  prints "first at device 1403.750 s", beside the `chg=POLICY` reports that pull
  fn 1 and fn 2 to `avail=UNAVAILABLE health=FAULT` - the fault record reads
  `PAYLOAD_INHIBIT fn=1 iid=3 seq=1 mid=0 role=NONE state=FAULT reason=HEALTH`,
  and the Function drops back to `ARMED` with `chg=FUNCTION chg_req=(0,0)`, the
  cause re-noted by the device rather than by the request.
- `STATUSTEXT: never seen in this capture` - the fault path emits no status text,
  so this log is the fault witness and not the status-text witness.

### Run C - suspension and resumption, on the wire

Run C was made on the plain dropper build, reflashed for the purpose. The board
came back from a fresh boot at Instance epoch 1 and the log carries no `FAULT`
frame at all, which is how the image is identified: read the epoch and the fault
frames, not the header. This log's header names the fault-capable build instead,
because the driver's header string was written while that build was on the board.
The earlier `runA` is the same carelessness mirrored — its header names the plain
build while the board was already on the fault-capable one, at `curep=104` after
half an hour of strikes:

```
west build -b teensy40 -d build/teensy40-suspend --pristine=always -- -DCONFIG_PGM_PAYLOAD_DROPPER=y
```

```
python3 docs/evidence/payload-protocol-conformance/bench_capture_suspend_pc.py \
  > docs/evidence/payload-protocol-conformance/bench-capture-suspend-runC.log 2>&1
```

Result, 2026-12-05: exit 0, **13 claims checked, 0 failures**, 83 frames over
18.79 s, 0 bad/resync bytes. Against the step labels in the log:

- `1.` and `2.` - the probe refusal naming the epoch to adopt, and `INVALID_TARGET`
  for a `function_id` of 0, so the 0228bac refusal is witnessed on a second image.
- `3a.`/`3b.` - the two 400 ms rules each `COMMAND_ACK cmd=511 result=0(ACCEPTED)`;
  `3c.` shows both streaming with no capacity pressure, "fn2=7 fn3=7, 0 capacity
  STATUSTEXT" - 5.0 fps against the row's 6 fps budget.
- `4a.` - the interval-0 install of the third rule is `ACCEPTED`: "the check charges
  it at its own 0 interval, not at the 500000 ms default", and the same batch
  carries `STATUSTEXT sev=4 'payload stream rule suspended'`.
- `4b.` - the pairing, as the log asserts it: "'payload stream rule suspended' at
  9.267 s, install ack 9.267 s". The capacity pass runs at the end of the poll that
  took the command, so the notice leaves with the install's own answer instead of
  arriving on a later tick.
- `5a.`/`5b.` - the suspended rule dark for 3.508 s while the other two keep working
  ("dark for 3.508 s: fn1=0 fn2=9 fn3=8 scheduled frame(s)"), the removal that
  makes room, `STATUSTEXT sev=6 'payload stream rule resumed'` riding that
  removal's own ack ("resumed at 12.775 s, removal ack 12.775 s"), and the resumed
  rule back at the row's default rate ("fn 1 gaps after resume (default stream):
  [0.501, 0.5, 0.501, 0.501] s, median 0.501 s") while the removed one stops.
- `6a.`/`6b.` - both remaining rules removed and the schedule quiet again, "0 state
  frame(s) of the live epoch after the removal".

### What the failing attempts in front of them actually were

Nine fault attempts (`runA` through `runJ`) and one suspension attempt came
before the greens, and none of them was the device.

- **Warm restart eats the last frame - `runA` (8 failures), `runB` and `runC` (3
  each).** On the fault build without `CONFIG_PGM_RESTART_INSTANCE_ONLY=y` the
  Fail-safe restarts by warm `sys_reboot`, which takes the CDC-ACM link with it
  microseconds after the transmit, so the strike tick's whole emit - the
  `FAILED`/`FAULT` status, the health report, the fault record - dies in the
  buffer untransmitted. `runC` names it in its own failure text: "the reboot took
  the CDC buffer with it (warm-restart build: this capture needs
  CONFIG_PGM_RESTART_INSTANCE_ONLY=y)".
- **The driver crashing over its own data - `runD`, `runF`.** With the trio
  arriving for the first time, `runD` printed it and then died on a `TypeError`
  indexing a tuple member as a dict; `runF` died on a `KeyError` for
  `current_instance_epoch` while reading a refusal. The frames it had collected
  were already the ones the capture wanted.
- **A stale probe request id - `runE` (5 failures), `runF`.** The manager records an
  answer under its request id, so a driver that reuses an id is handed the
  recording back, epoch and all: `runE`'s probe reported epoch 22 while the device
  had already moved to 23, and everything after it - the `ARM`, the shot - was
  refused `STALE_INSTANCE` for naming an epoch the device had left behind. Every
  look at the clock and every shot now carries request ids of its own.
- **The strike prediction drifting - `runG` (1 failure), `runH` (4).** The driver
  aimed at the next ideal multiple of the recomputed 16.758802 s gap, but each
  restart adds its own overhead, so the strike slides along the device clock and
  the computed schedule fell into the dark after a few minutes of cycling ("5
  attempts, no straddle", "strike fell outside the ACTIVATING window"). The driver
  now predicts nothing and fires short grapple starts until one is in flight when
  the Instance strikes - `runK` needed 18.
- **Claim windows around the wrong frames - `runJ` (1 failure), suspension `runA`
  (3).** `runJ`'s strike landed inside the same 100 ms tick as the grant, so no
  later tick carried `EXECUTING`, and a claim that demanded `EXECUTING` outright
  called a conformant run a miss; it now accepts either and prints the measured
  grant-to-`FAILED` span so the log says which of the two the wire showed.
  Suspension `runA` had both status texts on the wire (9.305 s and 12.819 s) but
  riding the install's and the removal's own ack batches, and the claims were
  looking in the step windows *after* them, where no text could ever be; moving the
  windows onto the batches they judge brought `runB` and `runC` back 13/0.

### Operational note - a warm restart can swallow the last frame

On a warm restart (`sys_reboot`) the CDC link goes with it, so the final status of
the run that triggered the restart dies untransmitted. That is why the fault
capture needed `CONFIG_PGM_RESTART_INSTANCE_ONLY=y`: an Instance-only restart
leaves the serial link and the installed stream rules alone, so the strike tick's
frames arrive and the probe afterwards answers the moved epoch. It is a device
property rather than a defect, and it is worth a Client knowing - **a restart of
the whole component can swallow the last frame**, so a Client that must not lose a
final status re-reads it under the same key (the recorded-status replay of ticket
02) instead of waiting for a frame that never left the board. Whether the
interface control document's open-questions list should carry it is the document
owner's call; it is recorded here as observed.

---

## 6. Board state as left

As of 2026-12-05, at the end of the section 5 round: the board runs the
fault-capable dropper image at `build/teensy40-fault/zephyr/zephyr.hex`
(`-DCONFIG_PGM_PAYLOAD_DROPPER=y -DCONFIG_PGM_FAULT_PROFILE=2
-DCONFIG_PGM_RESTART_INSTANCE_ONLY=y`), the image both green follow-up runs were
taken on. With profile 2 and seed 0 it is not a steady board: every Instance
strikes 16.758802 s after its first tick and the Fail-safe restarts the Instance,
so the epoch climbs about once every 17 s whether or not a Client is talking to it
- `runK` watched 83 -> 84, the suspension driver attached at 214 a while later and
at 1 again after a boot. The bomb row's one-unit store is a property of the bomb
image, not of this one; the bomb, dropper and plain-suspend builds are still in
`build/teensy40`, `build/teensy40-dropper` and `build/teensy40-suspend`, and
flashing any of them takes the §5 procedure. The port enumerates as
`/dev/cu.usbmodem101` since the reflash renumbered the CDC-ACM node, and
`bench_capture_base.py` now takes whatever `/dev/cu.usbmodem*` exists rather than
the recorded `/dev/cu.usbmodem21213101`. The port is idle; no loader and no capture
script is left running, and the board is cycling on its own. The pass is on the
wire: sections 2 and 5 have the logs.

---

## 7. The #33-#36 conformance round - the round of 2026-12-07

Board: the bomb row at tip `eacaadb`, hex built 17:01 and running since ~17:05
(`sys 2 / comp 190`, payload 11, epoch 2 through the settings persistence, fault
profile off, signing off) on `/dev/cu.usbmodem21213101`. Host suites 29/29 green
at this tip. `bench_capture_conformance_round_pc.py` claims the round's four
surfaces on one boot: the served catalogue's boot surface, the Events interface
(cadence, emission, buffer), the FTP read side, and step-5 inertness. The bench
Client speaks neither FTP nor the Events interface yet, so the script drives
those two by hand and reuses the house harness for everything else. Because the
bomb store holds one unit and only a fresh boot refills it, the script detects
the store's shape from its `PAYLOAD_STATE` pull and runs the fresh path (ARM,
ACTIVATE, catch the EVENT as it issues) or the post-activation path (the same
EVENT from the eight-deep buffer through `REQUEST_EVENT`, step 5 witnessed by an
ARM of fn 2, which spends nothing and - per the firmware's own rule - completes
`SUCCESS` again on every later run).

**The harness repair first.** Commit 81c744a moved this directory out of
`.scratch/` and the firmware under `payload_manager_firmware/`, and
`bench_capture_base.py` still resolved `REPO` two levels up with the old `lib/`
path: every generated-header glob missed, and the harness parsed with empty id
and CRC tables, counting every frame as junk. The paths now point where the
tree actually is, and the decoder grew, additively, for `EVENT`,
`CURRENT_EVENT_SEQUENCE`, `RESPONSE_EVENT_ERROR`, `COMPONENT_METADATA`,
`FILE_TRANSFER_PROTOCOL` (header fields enough to reassemble bursts) and the
`descriptor_revision` / `catalogue_revision` / `catalogue_file_crc` fields - the
earlier logs in this directory decode unchanged.

### Run A - the live Activation, and the bench transport limit (23 claims, 5 failures)

`runA` (17:45:42, 41.76 s, 207 frames) caught everything the fresh boot allows.
The probe was refused `UNSUPPORTED` and named epoch 2; `CURRENT_EVENT_SEQUENCE`
broadcast sequence 0 at host-measured gaps of 3.003 s; the catalogue status
answered `AVAILABLE`, revision 1, file crc `82459eb2`; both `PAYLOAD_INFO`
frames reported `descriptor_revision` 1; `REQUEST_EVENT` for sequence 0 while
the buffer held nothing answered `RESPONSE_EVENT_ERROR` reason `UNAVAILABLE`
with `sequence_oldest_available` 1, addressed to the requester; `ARM` was
accepted `COMPLETED/SUCCESS` although no `CONTROL_STATUS` (512) had ever been
received on the link - step 5 permissive; `ACTIVATE` went `EXECUTING` at
15.989 s and `COMPLETED/SUCCESS` at 16.089 s, and the same millisecond carried
the bound EVENT: id `3187671041` (= `190<<24 | 1`), sequence 1 where the
broadcasts had said 0, args `0b0001000200000000000000` - payload 11, function
1, epoch 2 little-endian - `log_levels` `0x66`, destination broadcast. A
`REQUEST_EVENT` at sequence 1 re-sent it byte-identically, and one at the
long-lost 0 answered `UNAVAILABLE` naming 1 as the oldest held.

Its five failures were two things. The CEQ claim's 7 s window could hold only
two broadcasts - the measured median was already exactly 3.003 s - so the window
widened to 10 s. The other four chained off one wire finding, the operational
note below.

### Run B - green (21 claims, 0 failures)

`runB` (46.14 s, 188 frames) ran the post path on the same boot, as printed
after the state pull. The EVENT evidence came from the buffer: `REQUEST_EVENT`
at the number the broadcast names returned `activation_completed` - composed
id, the same 12 identity bytes, `0x66`, destination `(0,0)` - and repeat pulls
answered byte-identically. Step 5 was witnessed by arming fn 2, which spent
nothing and answered `COMPLETED/SUCCESS` with still no `CONTROL_STATUS` ever
received. The catalogue came off the wire complete: 966 bytes exactly as the
ICD sizes it, parsing as JSON, whose CRC32 equals the `CalcFileCRC32` answer
equals `catalogue_file_crc` - `82459eb2` three ways. `/COMPONENT.metadata`
listed the catalogue and `/EVENTS.metadata` under `COMP_METADATA_TYPE_EVENTS`
(4); `/EVENTS.metadata` defines the three bound events under `3187671041`,
`...42` and `...43`. No `FILE_TRANSFER_PROTOCOL` frame appeared outside the
fetch windows, before the first request or after the last `TerminateSession`.

### Operational note - the bench CDC link truncates a full-document burst

A `BurstReadFile` of the 966-byte catalogue answers one 262-byte ACK plus five
more in one tick's flush, and the link lost the last two every time: the first
three data frames arrive in the ACK's millisecond, and 197 bytes - the same
197 in all three attempts, a buffer boundary rather than noise - never arrive
whole, leaving no `burst_complete` on the wire. Documents of two data frames or
fewer always fit. The bytes died in the bench transport, not in the manager: the
ACK named the full 966 remaining, the arriving offsets were gapless, and the
document reassembled through the client's `ReadFile` fallback carries the CRC
that matches both authorities. The capture therefore claims the truncation
itself - it passes only when bad resync bytes show frames arriving corrupted
(a silently missing frame stays a failure) - and finishes the file with
`ReadFile` at the stopped offset, which is what a MAVLink FTP client does. A
real link with flow control should not show it; the number is worth knowing if
someone sizes the board's CDC transmit buffer next.

*Closed 2026-12-09.* The bench link got that flow control: `d60cdcf` set
`hw-flow-control` on the `cdc-acm-uart` devicetree nodes, the driver's own knob
that makes `poll_out` wait for ring space instead of discarding the tail. The
re-capture is `bench-capture-conformance-round-runC.log`: the same
`BurstReadFile` answers one ACK plus five 239-byte data frames, the last flagged
`burst_complete`, arriving paced over ~3 ms; 0 bad bytes in the whole 44.77 s
log, no `ReadFile` fallback, 966 bytes and CRC `3b2f6a7c` three ways. The
truncation above stands as the pre-fix observation.

### Other things the logs show

- Every attach toggles the board's link record with the port's DTR: a
  link-loss `PAYLOAD_INHIBIT` pair (`reason=COMMUNICATION`) raises and clears
  around each open, at the renewal rate. The inertness claims count only FTP
  frames, so renewals cannot fake a violation.
- The Events cadence measured 3.003 s median against the 3 s nominal,
  `CURRENT_EVENT_SEQUENCE` riding the change-driven reserve; heartbeats 1 Hz.
- The boot frame's reset flag stayed unwitnessed, as expected: the board had
  been up ~40 minutes at every attach, and every broadcast after it carries
  flags 0 - the half of the claim that no later broadcast repeats it. The link
  has no reboot command, so the flag itself needs a flash to see.

Board left: the `eacaadb` bomb image post-activation - fn 1 `COMPLETED` with
its `LOCKOUT` inhibit pair renewing at 2 Hz, fn 2 armed by the run, CEQ
sequence 1, epoch 2, the store spent until the next boot (the §5 procedure).
No capture left running.
