# Client Interface Guide — driving the simulated Payload

**Who this is for.** Anyone writing the thing that talks to this board: the Python bench client,
the drone's payload-control server, or a ground station that wants to be a Client. It is ordered the
way a client meets the device — connect, discover, ask, arm, fire, watch, survive a restart — rather
the way the firmware is built.

**Two documents, one authority.** `docs/interface-control-document.md` is the contract: it decides
what is true. This guide is how to drive it, with the flows checked against real captures from
flashed hardware. Where a diagram, a habit, or this guide disagrees with the contract, the contract
wins.

**Diagrams.** The upstream sequence diagrams live under
`docs/user/Message Handling Flow Examples/generic_payload_sequences_svg/`. To keep the references
short, `<svg>/` below means that directory. §14 maps all forty-five of them against what this device
actually does, so nobody has to guess whether a diagram they have read applies.

**What to read next.** `GLOSSARY.md` for the vocabulary, which the contract and this guide use
exactly: Payload Manager, Payload, Function, Mode, Client, Activation, Replenishment, Instance,
Inhibit record, Stream rule, Renewal duty, Manager epoch, Safe separation timer, Fail-safe.
`docs/adr/0001`–`0007` for the seven decisions worth defending, each with what it forecloses.
`tests/*.c` for executable examples of every request and refusal shape — cheaper to read than to
reconstruct from a log. And `.scratch/generic-payload-manager/bench-capture-*` for the six hardware
runs this guide's examples were taken from — bomb, firearm, dropper, fault, signing and a power pull,
four of them written up in markdown with the logs beside them and the other two as logs.

This guide replaces `docs/handoff-bench-client-and-drone-server.md`, the throwaway note that started
the client and drone-server efforts and which the spec expected to be discarded once they were
running.

---

## 1. Before the first byte

**Generate the dialect; do not hardcode ids.** The dialect is pinned at library commit
`6375c3447c08ee41efc4803d4533af6d64478c8c`, `military.xml` blob `f2398fd6aa7354c1e126bf2404cd69d93019ff56`.
Generated headers are **not committed**, and a stock client library does not bundle them, so a client
needs its own generation from the same pin:

```sh
stage=$(mktemp -d)
cp "$(python -c 'import os,pymavlink;print(os.path.join(os.path.dirname(pymavlink.__file__),"message_definitions","v1.0"))')"/{common,standard,minimal,military}.xml "$stage"/ 2>/dev/null
cp lib/military.xml "$stage"/
python -m pymavlink.tools.mavgen --lang=Python --wire-protocol=2.0 --output=/tmp/mil "$stage/military.xml"
```

Two things that cost time if discovered late: `military.xml`'s `<include>common.xml</include>` only
resolves when it sits beside the standard definitions, which is why there is a staging directory; and
`--lang=Python` writes a **single module file** (`/tmp/mil.py`), not a package, so import it under a
legal module name. Both observed with pymavlink 2.4.50, whose `MAVLink(file, sysid, compid)` takes no
`encoding` keyword either.

Ids you will actually see — HEARTBEAT 0, TIMESYNC 111, COMMAND_LONG 76, COMMAND_ACK 77,
SETUP_SIGNING 256, PAYLOAD_INFO 53100, PAYLOAD_STATE 53101, PAYLOAD_RESOURCE 53102,
PAYLOAD_INHIBIT 53103, PAYLOAD_MEASUREMENT 53104, PAYLOAD_OPERATION_REQUEST 53105,
PAYLOAD_OPERATION_STATUS 53106, PAYLOAD_OPERATION_CANCEL 53108, PAYLOAD_CATALOGUE_STATUS 53107. The
generic payload messages exist only in this dialect, so even a client that knows `common` needs the
generated one to name and parse them.

**Identity.** System **2**, component **190**, one component per Payload, and the Payload Manager is
the device itself — there is no separate manager to address. The bench client in these captures
speaks as `1/0`; the device answers the origin of a request rather than a routing field.

**Message ids are not the only thing pinned.** `crc_extra` per message comes from the generated
headers too. Validating a frame's CRC against the wrong `crc_extra` looks exactly like a lost byte.

## 2. Opening the link

The Teensy's MAVLink UART is a USB CDC-ACM virtual port, and that has two consequences a client owns.

**Hold DTR or you read link-down.** A device-side CDC port cannot see the cable; what it can see is
the host data-terminal signal. The board polls DTR every 100 ms and reports it through the link-loss
record. So the record is **raised until a host opens the port**, and arming is refused while it is
raised. A client that opens the port but does not assert DTR reads the link down and cannot arm.
The Nucleo's real UART has no such line state, so its link-loss record is simply never raised.

**The first read is a burst, not a rate.** Opening the port flushes the device's 1024-byte CDC ring
buffer at once. Saved drains have come back as **45 heartbeats at once on one capture and 39 on
another**, because the buffer holds roughly a second's traffic and a heartbeat is 1 Hz. Drain before
you measure anything periodic, or your 1 Hz heartbeat will look like 40 Hz.

What arrives at the open, from `bench-capture-signing-runA.log` — note the burst is truncated by the
ring buffer, so `report_sequence` jumps:

```
PAYLOAD_STATE      fn=1 ep=1 seq=22  act=ARMED avail=AVAILABLE health=NOMINAL
PAYLOAD_INHIBIT    fn=2 iid=2 seq=4  mid=0 role=NONE state=CLEAR reason=COMMUNICATION
HEARTBEAT          type=0 ap=8 base=0 custom=ARMED status=4
PAYLOAD_STATE      fn=1 ep=1 seq=243 act=ARMED avail=AVAILABLE health=NOMINAL
```

Every attach's backlog has carried that **`CLEAR` observation** of the link-loss record, which is
what lets arming succeed at all. The `ACTIVE` half of the story is the firmware's, not something the
captures show: the record is raised at boot and cleared when a host takes the port, so a Client
arriving before the clear finds arming refused.

**Nothing is *streamed* until you ask; that is not the same as nothing arriving.** With nothing armed
the only traffic is `HEARTBEAT` at exactly 1 Hz. But a live Function renews its `PAYLOAD_STATE`
unsolicited (§9), and any state or record change is reported unsolicited. Plan for three sources of
traffic — heartbeat, changes, and renewals — plus whatever rules you install. `custom_mode` mirrors
the **most advanced** Function's activation state, which is a convenience for a generic ground
station: when two Functions disagree, read `PAYLOAD_STATE`, not the heartbeat.

## 3. Discovery

Upstream flow: `<svg>/01-discovery.svg`. Our flow is that diagram **with the catalogue branch
replaced**, and this is the single biggest difference between the diagram and the device:

```
MAV_CMD_REQUEST_MESSAGE(PAYLOAD_CATALOGUE_STATUS)  ->  PAYLOAD_CATALOGUE_STATUS(mepoch=1 pc=1 fc=2 seq=1 state=UNAVAILABLE digest0=allzero)
MAV_CMD_REQUEST_MESSAGE(PAYLOAD_INFO, all)         ->  one PAYLOAD_INFO per Function
```

`COMPONENT_METADATA` never arrives, because the catalogue, the metadata exchange and file transfer
are deliberately off the connector. The status still reports honest **counts** (`pc` payloads, `fc`
functions) with `state=UNAVAILABLE` and the manifest digest all-zero — so do not treat the zero
digest as a hash you have seen, and use the documented fallback: enumerate with `PAYLOAD_INFO`.

Bomb image, verbatim:

```
PAYLOAD_INFO  pl=11 fn=1 type=65534 caps=511  pat=15 ep=1 plabel='bomb'    flabel='command-detonate'
PAYLOAD_INFO  pl=11 fn=2 type=65534 caps=1023 pat=15 ep=1 plabel='bomb'    flabel='proximity'
```

Dropper image:

```
PAYLOAD_INFO  pl=12 fn=1 type=502   caps=511  pat=51 ep=1 plabel='dropper' flabel='release'
```

Read `caps` as `PAYLOAD_CAPABILITY_FLAGS` and `pat` as `PAYLOAD_ACTIVATION_PATTERN` — and read that
field carefully, because it decides your whole interaction model (§5). `pat=15` is `SINGLE`,
`pat=51` is `MULTIPLE`. Note `1023` on the bomb's proximity Function: that is the `511` base plus
`SELF_ACTIVATING`.

Which payload is on the board is a **compile-time** choice — bomb 11, firearm 10, dropper 12 — so a
client must discover rather than assume, and a reflash changes the answer.

## 4. Asking for one thing

`MAV_CMD_REQUEST_MESSAGE` on `COMMAND_LONG`. The dialect fixes the fields; the reading is the
contract's:

| Parameter | Selects |
| --- | --- |
| 1 | the requested message id |
| 2 | `payload_id` |
| 3 | `function_id` |
| 4 | the record selector: `resource_id`, `inhibit_id` or `measurement_id` |

`MAV_CMD_SET_MESSAGE_INTERVAL` is the same reading shifted one place, because parameter 2 carries the
interval: selectors sit at 3, 4 and 5, and parameter 6 is unused.

**`0` is the wildcard at every level**, in both commands, and an unused selector may arrive as NaN —
which this device reads as `0`, testing every parameter for NaN before any float-to-integer
conversion. A selector that matches nothing returns **nothing**, not a fabricated record.

One deviation to know: a `PAYLOAD_RESOURCE` pull **ignores the record selector**. Pulling with a
`resource_id` the Payload does not have still answers its pool, because every row here owns exactly
one pool. Confirmed with a direct pull against the device rather than in the saved captures — a
`resource_id` of 7 answered the one-unit pool. `PAYLOAD_INHIBIT` and `PAYLOAD_MEASUREMENT` do honour
it: `record=2` answers the link-loss record, a never-raised record answers nothing (§7).

**The report arrives before the `COMMAND_ACK`.** Do not treat the acknowledgement as the answer to a
pull: it follows the report it was acknowledging. `result=0` is `ACCEPTED` and means "installed" or
"will answer", not "budgeted" (§8).

## 5. The activation pattern decides everything

`<svg>/13-multiple-use-operation.svg` is the closest thing to a definition of the pattern this
device's firearm and dropper implement, and its own dialect text is worth quoting: a `MULTIPLE`
Function "advertises `PAYLOAD_CAPABILITY_FLAGS_RESOURCE`, because **its state reads the same before
and after each action** and only `PAYLOAD_RESOURCE` shows that a unit has been used."

That is not a paraphrase, it is what the hardware produced. The dropper, eight items, spent one per
activation, while its `PAYLOAD_STATE` stayed `ARMED` throughout (`bench-capture-dropper-runA.log`;
the state lines below are the firearm's, from `bench-capture-firearm-runB.log`, which logged both
kinds):

```
PAYLOAD_RESOURCE  fn=1 res=1 seq=2 rem=6 cap=8 rep=1 state=AVAILABLE   dropper: a spend
PAYLOAD_RESOURCE  fn=1 res=1 seq=3 rem=5 cap=8 rep=1 state=AVAILABLE   dropper: another
PAYLOAD_STATE     fn=1 ep=1 seq=5 act=ACTIVATING ...                   firearm: an activation
PAYLOAD_STATE     fn=1 ep=1 seq=6 act=ARMED      ...                   firearm: back to ARMED
```

Three client rules follow, and all are traps if you guess:

- **Do not infer a spend from `PAYLOAD_STATE`.** Watch `PAYLOAD_RESOURCE`.
- **A `MULTIPLE` Function returns to `ARMED` after an activation, not to `COMPLETED`** — verified on
  the firearm, `act=ACTIVATING` then `act=ARMED` inside one activation. **The exception is the spend
  that empties the pool**: that run ends `COMPLETED`, and the Function is then spent. So a client
  watching only for `ARMED` will think a last-round activation failed to finish.
- `SINGLE` Functions do end `COMPLETED`, every time, with the pool at zero behind them.

The reachable activation states on this device are `DISARMED`, `ARMED`, `ACTIVATING` (for one tick)
and `COMPLETED`. The diagrams also use `ARMING` and `INACTIVE` — this device **never reports them**,
because arming and firing are simulated as instantaneous. That is a documented deviation, not a
race you lost.

## 6. Operations

Send `PAYLOAD_OPERATION_REQUEST`; **the answer is `PAYLOAD_OPERATION_STATUS`, never a
`COMMAND_ACK`.** Correlate on the keys the protocol defines: requester (system, component), session
id, request id. Consequences:

- A resend on a lossy link is safe: a repeat on the same key is answered as a `DUPLICATE` and does
  not re-run the operation. That is the mechanism behind `<svg>/36-lost-final-status.svg` and
  `<svg>/26-two-clients-with-the-same-request-id.svg`, where requester identity makes two clients'
  identical ids distinct.
- An arm already satisfied, arriving under a **fresh** key, is accepted rather than reported as a
  duplicate.
- The probe — operation `NONE` — asks for no change and answers the current Instance. It stands
  outside the gates: it answers `COMPLETED` + `SUCCESS` even under a Fail-safe.
- `PAYLOAD_OPERATION_CANCEL` is accepted and answered.

**The stage vocabulary is smaller than the diagrams suggest, and this is the trap most likely to
cost a client a timeout.** The dialect defines `RECEIVED`, `ACCEPTED`, `EXECUTING`, `COMPLETED`,
`REJECTED`, `FAILED`, `CANCELLING`, `CANCELLED`. This device emits **`EXECUTING`, `COMPLETED`,
`REJECTED` and `CANCELLED`, and never `RECEIVED`, `ACCEPTED`, `FAILED` or `CANCELLING`**. The one
other stage you may see is `UNKNOWN`, which is not a stage the device chose but the field left unset
— a duplicate is answered `UNKNOWN` + `DUPLICATE`, with no output fields. What a successful
activation actually looks like on the wire:

```
PAYLOAD_OPERATION_STATUS  op=ACTIVATE stage=EXECUTING  result=UNKNOWN      fn=2 req=1015090717
PAYLOAD_OPERATION_STATUS  op=ACTIVATE stage=COMPLETED result=SUCCESS       fn=2 req=1015090717
```

If you are waiting for `ACCEPTED` before you consider the device moving, you will wait forever. Do
not read `result=UNKNOWN` alongside `EXECUTING` as an error either — the result field carries nothing
until the stage says so. And do not confuse the `COMMAND_ACK` `result=ACCEPTED` (a command was
accepted) with an operation stage: different message, different vocabulary.

The refusal results, all of them, with what causes each: `INHIBITED` (an inhibit record holds —
§7), `WRONG_STATE` (a precondition: activating while disarmed, or activating a spent Function),
`UNSUPPORTED` (an operation the addressed Function does not advertise), `PREEMPTED` (a stop arrived
while an activation was running), `DUPLICATE` (§6 above). The gate order is fixed: capability, then
the fault gate, then the inhibit gate (`ARM` only), then the activation precondition. So a fault
reads `INHIBITED` rather than `WRONG_STATE`, and an unarmed activation reads `WRONG_STATE`.

## 7. Inhibit records, and the countdown that lies at zero

Three records, named by the contract because the catalogue would have named them:

| `inhibit_id` | Record | `inhibit_reason` | Linked measurement |
| --- | --- | --- | --- |
| 1 | Safe separation timer | `LOCKOUT` | id 1 while the window exists, role `REMAINING_UNTIL_CLEAR` |
| 2 | Link loss | `COMMUNICATION` | none (`measurement_id` 0) |
| 3 | Fault | `HEALTH` | none |

**Records are Payload-level and filed per Function.** Each is reported under every Function that
advertises `INHIBIT`, and each measurement under every Function that advertises `MEASUREMENT`. All
copies of one emission share one `report_sequence`, so **deduplicate on
(`inhibit_id`, `report_sequence`)** and likewise on resource id and measurement id. A report never
carries `function_id` 0 — zero means unknown in a report, not payload-level, even though a zero
selector in a *request* is the wildcard that matches every Function. A record that has never been
raised is **absent** from pulls and rules: the device says nothing about it.

`<svg>/19-arming-lockout-countdown.svg` is our safe-separation flow, identifiers aside (it uses
`inhibit_id=5` and `measurement_id=3`; ours are 1 and 1), and its title note is the rule: *the
countdown has ended, but the inhibition is still ACTIVE*. **Zero grants nothing.** Readiness is a
fresh report showing `CLEAR`, never a countdown that reached zero. Age every report from
`observation_time_usec` and `valid_for_msec`.

The measurement is sent **on request or on schedule only**, so a live countdown needs a Stream rule
(`MAV_CMD_SET_MESSAGE_INTERVAL` for `PAYLOAD_MEASUREMENT`). On the bomb image a 0.5 s rule streamed
the window 27.49 s down to 23.49 s, one `report_sequence` shared by both Functions; a one-shot pull
with no window open answered with no measurement at all, and a closed window reports
`measurement_id=0 role=NONE`.

**The lockout is Payload-level, which means it blocks a different Mode too.** This one was found on
hardware and is worth its own example, because a client that switches Modes will hit it. The firearm
has two Modes on one magazine; arming the second Mode while the window raised by the first Mode's
activation still held:

```
PAYLOAD_OPERATION_STATUS  op=ARM stage=REJECTED result=INHIBITED fn=2
PAYLOAD_INHIBIT           fn=2 iid=1 seq=2 mid=1 role=REMAINING_UNTIL_CLEAR state=ACTIVE reason=LOCKOUT
   ... 1.6 s later, five seconds after the activation that opened the window ...
PAYLOAD_INHIBIT           fn=1 iid=1 seq=3 mid=0 role=NONE state=CLEAR reason=LOCKOUT
```

And because that arm never took effect, every later activation of that Mode answered `WRONG_STATE` —
a confusing downstream symptom of an inhibit refusal a moment earlier. So: **to change Modes, wait
for a fresh `CLEAR`, then arm.** The gate applies to `ARM` only; an already-armed Function keeps
firing through a held window, which is what lets full-auto run six activations in a row.

## 8. Stream rules

Installed with `MAV_CMD_SET_MESSAGE_INTERVAL`, answered with `COMMAND_ACK`, removed by sending
interval `-1`, returned to default with `0`. Streamable: `PAYLOAD_INFO`, `PAYLOAD_STATE`,
`PAYLOAD_RESOURCE`, `PAYLOAD_INHIBIT`, `PAYLOAD_MEASUREMENT`, `PAYLOAD_CATALOGUE_STATUS`. The
`PAYLOAD_OPERATION_*` messages are never streamed and no rule applies to them — operation status
answers a request and nothing else.

Where the device departs from `<svg>/04-overlapping-streams.svg`, `<svg>/05-…` and
`<svg>/06-stream-limits.svg`, always deliberately:

- Overlapping wildcard rules **each keep their own schedule**; there is no per-record match
  resolution picking one shortest interval.
- A **full** rule table evicts the first entry and still answers `ACCEPTED`. `ACCEPTED` means
  "installed", not "budgeted" — `FAILED` and `TEMPORARILY_REJECTED` are never computed, and link
  capacity is never budgeted, so the `STATUSTEXT` the diagrams show a suspended rule producing is
  not sent.

## 9. Keeping state current, and reading its age

`<svg>/11-non-safe-state-kept-current.svg` and `<svg>/10-monitoring.svg` describe what keeps a live
Function fresh. This device implements the Renewal duty: a live Function's `PAYLOAD_STATE` is
repeated at **half its reported `valid_for_msec`**, independent of any rule you installed, with an
inclusive tail of three periods after it leaves the live set, and a quiet boot while nothing is
armed.

On the firearm image, with `valid_for_msec` 1000 on each Function, hardware produced exactly that
cadence:

```
[  5.573] PAYLOAD_STATE fn=1 ep=1 seq=1 act=ARMED
[  6.074] PAYLOAD_STATE fn=1 ep=1 seq=2 act=ARMED
[  6.576] PAYLOAD_STATE fn=1 ep=1 seq=3 act=ARMED
[  7.075] PAYLOAD_STATE fn=1 ep=1 seq=4 act=ARMED
```

Two client obligations: age reports from `observation_time_usec` on the instance-monotonic basis
(`<svg>/25-instance-monotonic-time-basis.svg`) and treat a report older than `valid_for_msec` as
stale rather than as a state; and get the time base with `TIMESYNC` — send `tc1=0` to ask, and read
the reply as **the device echoing your `ts1` back in its `tc1` and carrying its own clock in its
`ts1`**, nanoseconds:

```
request   TIMESYNC tc1=0    ts1=4660              (4660 = 0x1234, an arbitrary marker)
reply     TIMESYNC tc1=4660 ts1=1784683000000     (echo, then the device clock in ns)
```

There is no `tc2` field, whatever an older draft of the contract said.

## 10. Faults on the wire

`<svg>/10-monitoring.svg` again: a fault arrives as a state report and an inhibit record together,
and leaves the same way. The fault-injection image, verbatim:

```
PAYLOAD_STATE     fn=1 ep=1 seq=2 act=DISARMED avail=UNAVAILABLE health=DEGRADED
PAYLOAD_INHIBIT   fn=1 iid=3 seq=1 mid=0 role=NONE state=ACTIVE reason=HEALTH
PAYLOAD_INHIBIT   fn=2 iid=3 seq=1 mid=0 role=NONE state=ACTIVE reason=HEALTH
   ... hold ...
PAYLOAD_STATE     fn=1 ep=1 seq=7 act=DISARMED avail=AVAILABLE health=NOMINAL
PAYLOAD_INHIBIT   fn=1 iid=3 seq=2 mid=0 role=NONE state=CLEAR reason=HEALTH
```

A self-clearing fault reports the record `ACTIVE` and clears on its timer; a Fail-safe reports it as
`FAULT`, the dialect's way of saying *this one holds until restart*. **The refusal gate is keyed to
the fault record being active, not to the Fail-safe class**: while any fault is active every generic
operation but the probe is refused, `RESET` included. The fault record carries `role=NONE` and counts
nothing down.

The captures show the self-clearing shape — `HEALTH` with `DEGRADED`. The `FAULT` variant is what the
firmware reports for a held fault; it was not on the wire in these runs.

## 11. Restarts, epochs and the rules you installed

Three independent facts, and a client must not conflate them:

- **`manager_epoch` moved** (`PAYLOAD_CATALOGUE_STATUS`) → the manager restarted and **your Stream
  rules are gone**. Reinstall them. This is `<svg>/07-rules-reinstalled-after-a-restart.svg`.
- **`instance_epoch` moved** → the *Payload* restarted. A different fact. The device's instance-only
  restart option moves this one and leaves the manager epoch and your rules alone.
- **`report_sequence` restarted at 1** while the epochs jumped → a new Instance, not a new report of
  the one you knew. This is how you tell them apart.

Seen as a link gap on hardware, with the epochs on both sides (`bench-capture-fault-runD.log`):

```
 22.59  LINK SILENT after 22.59 s of traffic
        read failed: [Errno 6] Device not configured
 25.41  LINK RESTORED after a 2.82 s gap; the reopen dumped 6 buffered frames
 26.42  PAYLOAD_CATALOGUE_STATUS mepoch=9 ...          <- was mepoch=8 before the gap
 26.42  PAYLOAD_STATE fn=1 ep=9 seq=1 act=DISARMED     <- was ep=8; seq restarts at 1
```

A **physical power pull** behaves the same way and the store survives it: `mepoch=1`/`ep=1` before,
3.83 s with nothing on the bus, `mepoch=2`/`ep=2` after.

**A reflash is not a restart.** Programming the board erases the settings partition, so the epochs
restart at 1. A Client that had adopted a high epoch must treat a reflashed bench board as a fresh
manager, not as a regression. And per the epoch rules, a Client adopts a *lower* value only on
evidence the Instance is live — `<svg>/23-restart-during-a-request.svg` and
`<svg>/27-payload-replaced-during-a-request.svg` are the upstream shape of that, and note that where
diagram 25 refuses a stale-epoch probe, **this device answers stale-epoch requests rather than
refusing them**.

Do not compare the MAVLink packet `seq` across replays of a fault run: per the contract it counts per
channel for the life of the process, so it survives an instance-only restart but a real reboot starts
it over with everything else in RAM. The captures do not log it at all — replay equality there is
message kind and payload, which is the safer rule for a Client too.

## 12. Signing

Off by default, deliberately: the dialect itself names a bench or simulation as a setup without
authentication, and there is no key assignment mechanism in scope. With the switch raised:

- **Every outbound dialect frame carries a signature.** Measured: 54 of 54 inbound frames had
  `incompat_flags & 0x01`, all 54 verified.
- **Every inbound frame must be signed except `SETUP_SIGNING`**, which is accepted unsigned. An
  unsigned pull of a report that is never streamed got **nothing at all** — not even a
  `COMMAND_ACK` — while the identical signed pull got its report. Silence is the expected behaviour,
  not a stall.
- **The key is thirty-two zero bytes** unless the integrator fills `bench_secret_key` in the board
  layer. No well-known bench key is invented for this project, so this proves the mechanism, not key
  distribution.
- **Timestamps are microseconds, and the window is six seconds**, not the minute a library comment
  claims. A near-zero counter against a wall-clock peer never establishes at all: the device adopts
  the peer's large timestamp and then your small ones look ancient.

The block is thirteen bytes: link id, six-byte little-endian timestamp, then six bytes of SHA-256
over the key, the frame from the STX through the message id, the payload, the two CRC bytes and those
first seven bytes. A pymavlink client gets this for free; a hand-rolled one should copy it from
`mavlink_sign_packet()` in the generated headers rather than from memory.

## 13. What is deliberately absent, so a client must not wait for it

No payload catalogue document, no component metadata exchange, no file transfer. No events, current
event sequence or event bindings. No operator control arbitration, control status message or gateway
trust list. No typed profile traffic — capability profiles, profile actions, properties. No
`PROTECTIVE` Function. **No ESAD frame of any kind on the connector** — that track lives below the
Payload's own boundary, so a capture of this link is a true record of what a drone would see.

Practical reading: the bomb's two Functions report `VENDOR_DEFINED` and their reverse-domain keys are
named in the contract, not carried on the wire — recognise them from the document. And
`EXTENDED_SYS_STATE`, which `<svg>/44-recovery-parachute-through-two-flights.svg` leans on, is not
sent either.

## 14. Diagram map: all forty-five, against what this device does

**Matches, with our identifiers** — the flow is what this device does; proof named:

| Diagram | What it shows | Proof here |
| --- | --- | --- |
| `<svg>/19-arming-lockout-countdown.svg` | LOCKOUT record carrying a remaining-time measurement; countdown reaches zero while the record is still `ACTIVE` | bomb run streamed the window 27.49→23.49 s under a rule and refused an `ARM` while it held; the `CLEAR`-then-`ARM`-accepted pair is firearm run B |
| `<svg>/04-overlapping-streams.svg` | the diagram's own note is "one schedule each" per Function, which is exactly this device | seam: the rule table keys on (message, payload, function, record) with no per-record resolution |
| `<svg>/05-removing-a-rule-after-its-target-is-gone.svg` | a rule installs even when its selectors match no Function; removal answers `ACCEPTED` | seam: rule installation and removal by identical entry, `-1` to remove, `0` for default |
| `<svg>/07-rules-reinstalled-after-a-restart.svg` | manager epoch moves, so the rules may be gone | a real `sys_reboot` seen as a 2.82 s link gap with `mepoch` 8→9. The reboot was produced by the fault profile; the `FAULT`-class report itself was not on the wire |
| `<svg>/25-instance-monotonic-time-basis.svg` | the TIMESYNC estimate, the instance-monotonic basis, the probe answering the current Instance | the echo is captured: `tc1=0` asked, `tc1=4660 ts1=1784683000000` answered; the probe answers `COMPLETED`/`SUCCESS` everywhere |
| `<svg>/26-two-clients-with-the-same-request-id.svg` | requester identity makes two clients' identical ids distinct requests | proven at the seam (the duplicate key includes the requester); the bench used one requester, so the wire shows one |

**Matches in shape, with named differences:**

| Diagram | The difference |
| --- | --- |
| `<svg>/01-discovery.svg` | no `COMPONENT_METADATA`; the catalogue answers `UNAVAILABLE` with a zero digest, so use the `PAYLOAD_INFO` fallback |
| `<svg>/13-multiple-use-operation.svg` | never reports `ARMING`; never uses the `RECEIVED`/`ACCEPTED` stages (§6); and at exhaustion the diagram keeps the Function `ARMED` while this device ends that run `COMPLETED` |
| `<svg>/17-single-use-activation-interrupted.svg` | no `FAILED`/`FAULT` stage-result pair, because a simulated activation ends on the next tick; and after replenishment the diagram reports `INACTIVE`, where this device lifts `COMPLETED` back to `DISARMED` |
| `<svg>/18-request-refused-by-an-inhibition.svg` | the diagram refuses an **`ACTIVATE`** under `reason=DEVICE_INTERLOCK`; this device gates **`ARM` only** on a held record and never emits that reason. The refusal shape itself is exactly what the firearm run captured |
| `<svg>/10-monitoring.svg` | the diagram keeps `availability=AVAILABLE` with `health=DEGRADED` and streams a 500 ms measurement; this device reports `avail=UNAVAILABLE` throughout a fault |
| `<svg>/11-non-safe-state-kept-current.svg` | the suspended-rule `STATUSTEXT` is never sent here, because link capacity is not budgeted (§8) |
| `<svg>/06-stream-limits.svg` | `TEMPORARILY_REJECTED` and the capacity `STATUSTEXT` are never computed; a full table evicts the first entry and still answers `ACCEPTED` |
| `<svg>/23-restart-during-a-request.svg`, `<svg>/27-payload-replaced-during-a-request.svg`, diagram 25's probe | the diagrams refuse a stale-epoch request; **this device answers stale-epoch requests rather than refusing them** (the contract leaves `STALE_INSTANCE` open) |
| `<svg>/36-lost-final-status.svg` | the replay is recognised, but the answer here is stage `UNKNOWN` + result `DUPLICATE` with no output fields, not the recorded `COMPLETED` with output; and the diagram's request is a `PROFILE` action, which this device answers `UNSUPPORTED` |
| `<svg>/31-shared-resource-exhausted.svg` | **not the payload pool** — it is `STORAGE_INFORMATION` and a profile action, neither of which this device emits. For pool exhaustion use diagram 13 |


**Not implemented here** — a client must not wait for any of these: `<svg>/02-…` and
`<svg>/03-…` (router and gateway: this is one manager, no trust list); `<svg>/08-…` and
`<svg>/09-…` (wildcard query sizing, which presumes catalogue capacity budgeting);
`<svg>/12-payload-event.svg` (events absent); `<svg>/14-…` and `<svg>/15-…` (`INDEFINITE` and
`CONTINUOUS` patterns — no row uses them); `<svg>/16-…` (`SELF_ACTIVATING` is advertised on the
bomb's proximity Function but never exercised — activation here is requested); `<svg>/20-…`,
`<svg>/21-…`, `<svg>/38-…` through `<svg>/42-…` (multi-client pre-emption and the cancellation
nuances; generic cancel is accepted and answered, but nothing here runs long enough to need them);
`<svg>/22-request-from-a-station-not-in-control.svg` (no control arbitration);
`<svg>/24-stop-without-a-return-path.svg`; `<svg>/28-…`, `<svg>/29-…`, `<svg>/30-…`,
`<svg>/32-…`–`<svg>/35-…`, `<svg>/37-…`, `<svg>/43-…` (typed profile actions, properties, bound
services, relays — off the connector); `<svg>/44-…` (needs `EXTENDED_SYS_STATE`);
`<svg>/45-disarming-a-store-armed-through-esad.svg` (ESAD is below the connector).

## 15. A worked session, end to end

The firearm drain, condensed from `bench-capture-firearm-runA.log` (the pool at rest and the
lockout) and `bench-capture-firearm-runB.log` (the drain), which exercises the pool, the lockout,
exhaustion and the refusal vocabulary in one pass. Note the drain log does **not** start at a full
magazine: Run A had already spent one unit, and with faults off nothing reboots the device between
runs, so a client must read the pool rather than assume capacity.

```
open port, drain the backlog burst
MAV_CMD_REQUEST_MESSAGE(PAYLOAD_INFO, wildcard)     -> two PAYLOAD_INFO records, fn 1 and fn 2
MAV_CMD_REQUEST_MESSAGE(PAYLOAD_CATALOGUE_STATUS)   -> UNAVAILABLE, counts pc=1 fc=2
MAV_CMD_REQUEST_MESSAGE(PAYLOAD_RESOURCE)           -> fn=1 res=1 rem=30 cap=30 AVAILABLE
                                                        fn=2 res=1 rem=30 cap=30 AVAILABLE   (one pool, twice filed)
ARM fn 1                                            -> stage=COMPLETED result=SUCCESS
ACTIVATE fn 1                                       -> EXECUTING then COMPLETED/SUCCESS; rem 30 -> 29; state back to ARMED
wait for iid=1 to report CLEAR                      (five seconds; arming anything before this is refused)
ARM fn 2                                            -> COMPLETED/SUCCESS
ACTIVATE fn 2  x6                                   -> rem 28 -> 23 -> 18 -> 13 -> 8 -> 3 -> 0, state=EXHAUSTED
                                                        (the drain log began at 29 after the semi-auto round;
                                                         the last burst spends the 3 left, not 5)
ACTIVATE fn 2  again                                -> REJECTED / WRONG_STATE, with rem=0 EXHAUSTED beside it
DISARM fn 2                                         -> COMPLETED / SUCCESS
```

The reusable harness that produced these lines — `bench_capture.py` and its siblings under
`.scratch/generic-payload-manager/` — is standard library only, hand-parses v2 frames and validates
every CRC against the generated headers. It is a working reference for the byte-level details this
guide summarises.

## 16. The checklist

1. Generate the dialect from the pin; do not hardcode ids or `crc_extra`.
2. Assert DTR, then drain the backlog burst before measuring any rate.
3. Discover with `PAYLOAD_INFO`; ignore the zero manifest digest.
4. Read `activation_pattern` before designing anything else.
5. Expect `EXECUTING` and `COMPLETED`; never wait for `ACCEPTED`.
6. Deduplicate per-Function copies on `report_sequence`.
7. Never treat a countdown of zero as ready — wait for `CLEAR`.
8. Wait for `CLEAR` before arming a different Mode.
9. Age reports by `valid_for_msec`; stale is not a state.
10. Watch `manager_epoch` for your rules and `instance_epoch` for the Payload; a restarted
    `report_sequence` means a new Instance.
11. If signing is on, sign everything: silence, not an error, is what an unsigned frame gets.
