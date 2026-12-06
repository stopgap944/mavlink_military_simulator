# Bench capture — bomb run (ticket 13)

Evidence for ticket 13 (bench-link verification). A capture of the bench link is
compared against the intended wire surface of `docs/interface-control-document/interface-control-document.md` §14.

- Device: Teensy 4.0, system id 2, component id 190, `/dev/cu.usbmodem21213101`.
- Installed build: integration branch tip, **bomb** payload type
  (`PGM_PAYLOAD_BOMB`, default), fault profile **off**, signing **off**,
  `bench_time_scale` 1.0 (the truth — a 30 s safe separation window).
- Branch: `spec/generic-payload-manager`.

## Method

Standard-library capture only (no pyserial, no pymavlink, no client dialect module):
`docs/evidence/generic-payload-manager/bench_capture.py`. It opens the port with
`os.open(..., O_RDWR | O_NOCTTY)`, sets raw mode with `termios`
(`iflag=oflag=lflag=0`, `cflag |= CREAD|CLOCAL|CS8`, B9600 — irrelevant for CDC-ACM),
reads with `select`, and parses MAVLink v2 frames by hand
(`0xFD`, len, incompat, compat, seq, sysid, compid, 3×msgid, payload, 2×CRC = 12+len).
Every frame is CRC-validated: the X.25 CRC is recomputed over `[len … payload]` plus the
per-message `crc_extra` read from the generated headers (`#define MAVLINK_MSG_ID_*_CRC`),
and message ids are resolved by scanning the same headers for `MAVLINK_MSG_ID_*`.
Outbound frames are built by hand in struct-declaration order (= wire order) with the
device's `crc_extra`.

**Backlog drain.** Opening the port pushes the CDC ring backlog over USB as one burst;
the harness reads and discards a fixed 1.0 s window first, then measures only the steady
stream. The burst is reported separately so no rate is computed across it.

**DTR / link loss.** macOS's CDC-ACM driver does not expose `TIOCMGET`/`TIOCMBIS`
(`ENOTTY`), so the host cannot toggle DTR from the script; the driver asserts it on open.
The device's own link-loss record confirms it: every attach's backlog carried a
`PAYLOAD_INHIBIT` `iid=2` `state=CLEAR` `reason=COMMUNICATION` — the record clears the
moment the host holds the port open — and the later arm succeeded, which an active
link-loss record would have refused. See "Link loss" below.

## Capture A — the full activation cycle, taken on first attach

This is the authoritative bomb run: the store was still unspent, so arm → activate →
countdown ran live end to end.

```
=== initial drain (discarded backlog burst, first 1.0 s) ===
  drained 47 frames: {'HEARTBEAT': 45, 'PAYLOAD_INHIBIT': 2}
  drain inhibit record: fn=1 iid=2 seq=14 mid=0 role=NONE state=CLEAR reason=COMMUNICATION
  drain inhibit record: fn=2 iid=2 seq=14 mid=0 role=NONE state=CLEAR reason=COMMUNICATION
  bad/resync bytes: 23

=== enumerate: PAYLOAD_INFO wildcard (cmd 512 id 53100, sel 0/0/0) ===
  [  1.157] PAYLOAD_INFO    pl=11 fn=1 type=65534 caps=511  pat=15 ep=1 plabel='bomb' flabel='command-detonate'
  [  1.157] PAYLOAD_INFO    pl=11 fn=2 type=65534 caps=1023 pat=15 ep=1 plabel='bomb' flabel='proximity'
  [  1.157] COMMAND_ACK     cmd=512 result=0
  [  1.858] HEARTBEAT       type=0 ap=8 base=0 custom=DISARMED status=4

=== catalogue status: REQUEST_MESSAGE id 53107 (sel 0/0/0) ===
  [  2.667] PAYLOAD_CATALOGUE_STATUS mepoch=1 pc=1 fc=2 seq=1 state=UNAVAILABLE digest0=allzero
  [  2.667] COMMAND_ACK     cmd=512 result=0
  [  2.868] HEARTBEAT       custom=DISARMED status=4
  [  3.864] HEARTBEAT       custom=DISARMED status=4

=== one-shot state on request: REQUEST_MESSAGE id 53101 fn 1 ===
  [  4.167] PAYLOAD_STATE   fn=1 ep=1 seq=1  act=DISARMED avail=AVAILABLE health=NOMINAL dq=NOMINAL self=15
  [  4.167] COMMAND_ACK     cmd=512 result=0
  [  4.868] HEARTBEAT       custom=DISARMED status=4

=== arm fn 1 (OPERATION ARM) ===
  [  5.668] PAYLOAD_OPERATION_STATUS op=ARM stage=COMPLETED result=SUCCESS    fn=1 req=1 sess=1 curep=1 tgt=(1,0)
  [  5.668] PAYLOAD_STATE   fn=1 ep=1 seq=3  act=ARMED avail=AVAILABLE health=NOMINAL dq=NOMINAL self=15
  [  5.868] HEARTBEAT       custom=ARMED status=4
  [  6.169] PAYLOAD_STATE   fn=1 ep=1 seq=4  act=ARMED ...
  [  6.669] PAYLOAD_STATE   fn=1 ep=1 seq=5  act=ARMED ...
  [  6.869] HEARTBEAT       custom=ARMED status=4
  [  7.170] PAYLOAD_STATE   fn=1 ep=1 seq=6  act=ARMED ...

=== activate fn 1 (OPERATION ACTIVATE) ===
  [  7.171] PAYLOAD_OPERATION_STATUS op=ACTIVATE stage=EXECUTING  result=UNKNOWN    fn=1 req=2 curep=1 tgt=(1,0)
  [  7.171] PAYLOAD_STATE   fn=1 ep=1 seq=7  act=ACTIVATING ...
  [  7.171] PAYLOAD_RESOURCE fn=1 res=1 seq=1 rem=0 cap=1 rep=1 state=EXHAUSTED
  [  7.171] PAYLOAD_INHIBIT fn=1 iid=1 seq=1 mid=1 role=REMAINING_UNTIL_CLEAR state=ACTIVE reason=LOCKOUT
  [  7.171] PAYLOAD_INHIBIT fn=2 iid=1 seq=1 mid=1 role=REMAINING_UNTIL_CLEAR state=ACTIVE reason=LOCKOUT
  [  7.271] PAYLOAD_OPERATION_STATUS op=ACTIVATE stage=COMPLETED result=SUCCESS    fn=1 req=2
  [  7.272] PAYLOAD_STATE   fn=1 ep=1 seq=8  act=COMPLETED ...
  [  7.772] PAYLOAD_STATE   fn=1 ep=1 seq=9  act=COMPLETED ...   (renewal tail)
  [  7.872] HEARTBEAT       custom=COMPLETED status=4
  [  8.272] PAYLOAD_STATE   fn=1 ep=1 seq=10 act=COMPLETED ...
  [  8.773] PAYLOAD_STATE   fn=1 ep=1 seq=11 act=COMPLETED ...
  [  8.873] HEARTBEAT       custom=COMPLETED status=4

=== install measurement stream rule (cmd 511 id 53104, 0.5 s, wildcards) ===
  [  9.176] COMMAND_ACK     cmd=511 result=0
  [  9.677] PAYLOAD_MEASUREMENT fn=1 mid=1 seq=1 kind=DURATION_REMAINING_S val=27.494
  [  9.677] PAYLOAD_MEASUREMENT fn=2 mid=1 seq=1 kind=DURATION_REMAINING_S val=27.494
  [  9.777] PAYLOAD_STATE   fn=1 ep=1 seq=12 act=COMPLETED ...
  [ 10.178] PAYLOAD_MEASUREMENT fn=1/fn=2 mid=1 seq=2 val=26.994
  [ 10.678] PAYLOAD_MEASUREMENT fn=1/fn=2 mid=1 seq=3 val=26.493
  [ 11.179] PAYLOAD_MEASUREMENT fn=1/fn=2 mid=1 seq=4 val=25.992
  [ 11.679] PAYLOAD_MEASUREMENT fn=1/fn=2 mid=1 seq=5 val=25.492
  [ 11.884] HEARTBEAT       custom=COMPLETED status=4
  [ 12.180] PAYLOAD_MEASUREMENT fn=1/fn=2 mid=1 seq=6 val=24.991

=== arm fn 2 while window holds (OPERATION ARM) ===
  [ 12.181] PAYLOAD_OPERATION_STATUS op=ARM stage=REJECTED result=INHIBITED fn=2 req=3 curep=1 tgt=(1,0)
  [ 12.181] PAYLOAD_INHIBIT fn=2 iid=1 seq=2 mid=1 role=REMAINING_UNTIL_CLEAR state=ACTIVE reason=LOCKOUT
  [ 12.685] PAYLOAD_MEASUREMENT fn=1/fn=2 mid=1 seq=7 val=24.489
  [ 12.887] HEARTBEAT       custom=COMPLETED status=4
  [ 13.182] PAYLOAD_MEASUREMENT fn=1/fn=2 mid=1 seq=8 val=23.989

=== remove measurement rule (cmd 511 id 53104, interval -1, wildcards) ===
  [ 13.684] PAYLOAD_MEASUREMENT fn=1/fn=2 mid=1 seq=9 val=23.488
  [ 13.685] COMMAND_ACK     cmd=511 result=0
  [ 14.886] HEARTBEAT       (no further measurement after this point)
  [ 15.887] HEARTBEAT

SUMMARY  span 16.19 s, 61 frames, 23 bad/resync (all at the open boundary)
  COMMAND_ACK 5  HEARTBEAT 15  PAYLOAD_CATALOGUE_STATUS 1  PAYLOAD_INFO 2
  PAYLOAD_INHIBIT 3  PAYLOAD_MEASUREMENT 18  PAYLOAD_OPERATION_STATUS 4
  PAYLOAD_RESOURCE 1  PAYLOAD_STATE 12
  heartbeat intervals (steady): 1.01 0.996 1.004 1.0 1.001 1.003 1.001 1.004 1.001 1.006 1.003 0.998 1.001 1.001
```

Step-by-step against the contract:

- **Enumerate** — `PAYLOAD_INFO` wildcard returned both Functions: `command-detonate`
  (fn 1) `caps=511`, `proximity` (fn 2) `caps=1023` (511 + `SELF_ACTIVATING` 512), both
  `function_type=65534` (`VENDOR_DEFINED`), `activation_pattern=15` (`SINGLE`), labels
  correct, `instance_epoch=1`. Matches §3 and §4.
- **Catalogue status** — `PAYLOAD_CATALOGUE_STATUS` `pc=1 fc=2 mepoch=1`
  `state=UNAVAILABLE`, manifest digest all-zero. Matches §14 (counts filled, catalogue
  off) and §12 (manager epoch).
- **One-shot state on request** — `REQUEST_MESSAGE` id 53101 fn 1 returned exactly one
  fresh `PAYLOAD_STATE` (DISARMED, `self_activation=15` DISABLED for command-detonate)
  + `COMMAND_ACK ACCEPTED`. Matches §6.
- **Arm** — `PAYLOAD_OPERATION_STATUS` `ARM/COMPLETED/SUCCESS`, then `PAYLOAD_STATE`
  fn 1 → `ARMED`, and the **renewal duty** on the wire: seq 3→6 at 500 ms (half the
  1000 ms validity) while live. Matches §7 and §11.
- **Activate** — `ACTIVATE` answered `EXECUTING/UNKNOWN` then `COMPLETED/SUCCESS` on the
  first later tick (~100 ms); the Function showed `ACTIVATING` for one tick then
  `COMPLETED`; the pool spent to `rem=0 EXHAUSTED`; the Activation opened the safe
  separation record, co-issued `ACTIVE/LOCKOUT` under **both** Functions with the linked
  `measurement_id=1 role=REMAINING_UNTIL_CLEAR`. Matches §7, §8, §15 (instant activation).
- **Countdown under a rule** — after installing a 0.5 s `PAYLOAD_MEASUREMENT` rule the
  countdown streamed (27.49 → 23.49 s, one `report_sequence` shared by the fn 1 and fn 2
  copies, so a client dedups on `(measurement_id, report_sequence)`). No measurement
  arrived **before** the rule — measurement rides rules/requests only. Matches §5.
- **Arming refused while the window holds** — `ARM` on fn 2 (proximity, still DISARMED)
  answered `REJECTED/INHIBITED` with the holding `iid=1 ACTIVE/LOCKOUT` co-issued beside
  it. Matches §7.
- **Renewal tail** — fn 1 kept renewing `COMPLETED` after leaving the live set (seq
  8→12) and then went quiet. Matches §11.

## Capture B — deterministic re-run (TIMESYNC + one-shot pulls + spent store)

Taken later; the single store unit is spent and the board cannot be rebooted from the
connector on this build, so this run exercises the one-shot pulls and the spent-pool
refusal. Raw log: `bench-capture-bomb-runB.log`.

Key lines:

- `TIMESYNC` request `tc1=0, ts1=0x1234` answered
  `TIMESYNC tc1=4660 ts1=1784683000000` — the reply echoes the request `ts1` into its
  `tc1` and carries the device clock in nanoseconds in `ts1` (1784.683 s uptime). The
  10th intended kind, and it proves the device clock basis.
- One-shot `PAYLOAD_RESOURCE` wildcard → two copies (`fn=1` and `fn=2`, `res=1
  rem=0 cap=1 rep=1 EXHAUSTED`) — the one pool filed under every Function advertising
  the capability, dedup on `resource_id`. §8.
- One-shot `PAYLOAD_INHIBIT` wildcard → `iid=1` (safe separation) `CLEAR/LOCKOUT` with
  `measurement_id=0 role=NONE` (window closed, so the countdown link is dropped), and
  `iid=2` (link loss) `CLEAR/COMMUNICATION`, both filed under fn 1 and fn 2. §5.
- One-shot `PAYLOAD_MEASUREMENT` wildcard → `COMMAND_ACK ACCEPTED` and **no** measurement
  record (window closed): a pull with nothing to return still answers `ACCEPTED`. §6.
- **Arm fn 2 (proximity)** → `ARM/SUCCESS`, `PAYLOAD_STATE` fn 2 → `ARMED` with
  `self_activation=51` (`ENABLED`, the proximity self-activating flag) and renewals at
  500 ms. §3, §7, §11.
- **Activate fn 2** against the spent pool → `REJECTED/WRONG_STATE` with a co-issued
  `PAYLOAD_RESOURCE … EXHAUSTED`, and fn 2 stays `ARMED`. Matches §8 and §10 (dry pool
  is a wrong-state, not an inhibited, refusal).
- Install then remove the measurement rule → `COMMAND_ACK ACCEPTED` each; no measurement
  stream because the window is closed. §6.
- The heartbeat `custom_mode` stayed `COMPLETED` throughout (fn 1 `COMPLETED` outranks
  fn 2 `ARMED` on the ladder) — the heartbeat mirror rule §2 on the wire.

## Intended wire surface — what was seen

Across Capture A and Capture B the only message kinds observed on the connector are the
intended set; none was unexpected and none of the intended kinds was missing:

| Intended (§14 Sent) | Seen | How |
| --- | --- | --- |
| `HEARTBEAT` | yes | steady background, 1 Hz (intervals 0.996–1.014 s) |
| `TIMESYNC` | yes | Capture B, in answer to a `tc1=0` request (not requested in Capture A) |
| `COMMAND_ACK` | yes | answers to every `REQUEST_MESSAGE` / `SET_MESSAGE_INTERVAL` (`result=0`) |
| `PAYLOAD_INFO` | yes | enumerate, both Functions |
| `PAYLOAD_STATE` | yes | one-shot, change reports, renewal duty/tail |
| `PAYLOAD_RESOURCE` | yes | activation spend, one-shot pull, spent-pool co-issue |
| `PAYLOAD_INHIBIT` | yes | safe separation, link loss (both raised records pulled CLEAR) |
| `PAYLOAD_MEASUREMENT` | yes | countdown under a rule (Capture A); a closed-window pull is silent (Capture B) |
| `PAYLOAD_CATALOGUE_STATUS` | yes | counts + `UNAVAILABLE` + unfilled digest |
| `PAYLOAD_OPERATION_STATUS` | yes | every operation answer (`SUCCESS`/`UNKNOWN`/`INHIBITED`/`WRONG_STATE`) |

`PAYLOAD_OPERATION_REQUEST` and `PAYLOAD_OPERATION_CANCEL` are inbound only and never
emitted; `TIMESYNC` appears only when requested — both are the contract's intent, not
gaps.

## Deliberately not sent — verified absent

Over the whole capture (both attaches' ~17 s and ~20 s of steady stream, plus the
discarded backlogs of 45 and 39 queued heartbeats — i.e. roughly half a minute of device
uptime since the last attach plus the live runs), **none** of the following ever
appeared. The backlog contained only `HEARTBEAT` and the link-loss `PAYLOAD_INHIBIT`, so
even a once-at-startup message would have shown.

| Not sent | What would have appeared | Seen |
| --- | --- | --- |
| ESAD-specific track | `ESAD_STATE` 53030, `ESAD_ARMING` 53031, `ESAD_CONFIG` 53032 | no |
| Catalogue document / file transfer | `FILE_TRANSFER_PROTOCOL` 110 (the catalogue JSON would ride it) | no |
| Component metadata exchange | the component-metadata handshake messages | no |
| Events, current event sequence, event bindings | any event message | no |
| Operator control arbitration, control status, gateway trust list | `CHANGE_OPERATOR_CONTROL` 5 / `_ACK` 6 and the control-status message | no |
| Typed profile traffic (capability profiles, profile actions, properties) | a profile message, or an operation status carrying a profile result | no |

The legacy ESAD-specific messages the ticket names — `ESAD_STATE` and `ESAD_ARMING`
(and `ESAD_CONFIG`) — are the two-plus one that would have carried the device's own state
and arming request; they did not appear anywhere.

## Link loss

The link-loss record (`iid=2`, `reason=COMMUNICATION`) is the observable form of the bench
link on a CDC-ACM device (ICD §5). Each attach's backlog carried its `CLEAR` report
(`state=CLEAR`), confirming DTR rose when the host opened the port. Across the successive
harness attaches the record's `report_sequence` climbed 14 → 16 → 18 → 20 → 21, consistent
with a raise (DTR low, host detached) on each close and a clear on each reopen — the only
half I cannot read directly is the raise, because the host is gone when it fires. Arming
succeeded throughout, which an active link-loss record would have refused.

## Reboot as a link gap (step 3)

No reboot could be produced from the connector on this build. With fault injection
compiled off, `payload_manager_needs_restart` is never set (only a Fail-safe demands a
restart), and no inbound command triggers one — so the board's `sys_reboot` path is
unexercised. The capture confirms the device never rebooted between runs: `instance_epoch`
and `manager_epoch` stayed at 1, and the `TIMESYNC` device clock rose monotonically
1456.8 s → 1784.7 s with no gap.

What a real reboot must show, and what I would look for on the fault build (Fail-safe
profile → `board_restart` → `sys_reboot`): the byte stream stops (the link drops), the
device raises the link-loss record on the way out, several seconds of silence, then the
port re-enumerates and a backlog drains; across that gap **both** the `instance_epoch`
and the `PAYLOAD_CATALOGUE_STATUS.manager_epoch` must move forward, and the device clock
(`TIMESYNC ts1` and `observation_time_usec`) must restart near zero. Stream rules must be
reinstalled after the gap (the manager epoch moved). The physical power-cycle survival of
the stored `instance_epoch` likewise cannot be shown here — I cannot power-cycle the board.

## Findings and gaps

1. No code deviation was forced by the capture: every observed frame matches the
   contract. The capture's value is that it closes the board-layer acceptance for the
   bomb run and the deliberately-not-sent list.
2. **TIMESYNC reply field naming (documentation).** The device answers a `tc1=0` request
   by echoing the request `ts1` into its `tc1` and putting the device clock (ns) in its
   `ts1`. The ICD §9 described the device clock as arriving "in `tc2`" — there is no
   `tc2` field on `TIMESYNC`; the clock lands in `ts1`. Not a wire fault; the contract's
   field naming was tightened to match the wire. Recorded here and in the contract's
   open items.
3. **Counters are process-life.** With no reboot path on this build, report sequences,
   the catalogue report sequence, the link-loss `report_sequence` and the `TIMESYNC`
   device clock keep rising across harness attaches; only relative order within one
   capture is meaningful (as §13 already warns for `seq`). The absolute epoch (1) is the
   one stable value across all captures.

No fix beyond (2) was warranted; (3) is a reading, already covered by the contract.
