# Client Interface Guide — driving the simulated Payload

**Who this is for.** Anyone writing the thing that talks to this board: the Python bench client,
the drone's payload-control server, or a ground station that wants to be a Client. It is ordered the
way a client meets the device — connect, discover, ask, arm, fire, watch, survive a restart — rather
the way the firmware is built.

**Two documents, one authority.** `docs/interface-control-document/interface-control-document.md` is the contract: it decides
what is true. This guide is how to drive it, with the flows checked against real captures from
flashed hardware. Where a diagram, a habit, or this guide disagrees with the contract, the contract
wins.

**Diagrams.** The upstream sequence diagrams live under
`docs/sequence-diagrams/generic_payload_sequences_svg/`. To keep the references
short, `<svg>/` below means that directory. The contract's §19 maps all forty-five of them
against what this device actually does, so nobody has to guess whether a diagram they have read
applies; §14 here is what that map means for a client. Read the map knowing what the contract
knows: the diagrams are illustrations, so an `ACCEPTED` stage and an acknowledgement arriving
before its report are things the diagrams drew, not things the protocol demands.

**What to read next.** `GLOSSARY.md` for the vocabulary, which the contract and this guide use
exactly: Payload Manager, Payload, Function, Mode, Client, Activation, Replenishment, Instance,
Inhibit record, Stream rule, Renewal duty, Manager epoch, Safe separation timer, Fail-safe.
`docs/adr/0001`–`0007` for the seven decisions worth defending, each with what it forecloses.
`payload_manager_firmware/tests/*.c` for executable examples of every request and refusal shape — cheaper to read than to
reconstruct from a log. And `docs/evidence/generic-payload-manager/bench-capture-*` for the six hardware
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

The Teensy's MAVLink UART is by default a USB CDC-ACM virtual port, and that has two
consequences a client owns.

**Hold DTR or you read link-down.** A device-side CDC port cannot see the cable; what it can see is
the host data-terminal signal. The board polls DTR every 100 ms and reports it through the link-loss
record. So the record is **raised until a host opens the port**, and arming is refused while it is
raised. A client that opens the port but does not assert DTR reads the link down and cannot arm.
The Nucleo's real UART has no such line state, so its link-loss record is simply never raised.

**The first read is a burst, not a rate.** Opening the port flushes the device's 1024-byte CDC ring
buffer at once. Saved drains have come back as **45 heartbeats at once on one capture and 39 on
another**: the ring holds roughly forty-five unsigned heartbeat frames, so a full one is some
forty-five seconds of 1 Hz traffic — the backlog the device built while the host was away. Drain before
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
unsolicited (§9), a raised Inhibit record renews itself the same way, and any state or record
change is reported unsolicited. Plan for three sources of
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

That line was captured before the conformance pass. The dropper row answers **three**
`PAYLOAD_INFO` records now: `release` (type 502, caps 511, pat 51), `marker-light` (type 800
`ILLUMINATION`, caps 412, pat 85 `CONTINUOUS`) and `grapple` (type 500 `CARGO_GRIPPER`, caps 408,
pat 60 `INDEFINITE`). Enumerate rather than assume a Function count.

Read `caps` as `PAYLOAD_CAPABILITY_FLAGS` and `pat` as `PAYLOAD_ACTIVATION_PATTERN` — and read that
field carefully, because it decides your whole interaction model (§5). `pat=15` is `SINGLE`,
`pat=51` is `MULTIPLE`. Note `1023` on the bomb's proximity Function: that is the `511` base plus
`SELF_ACTIVATING`, and that Function now acts on its own about five seconds after it is armed,
without a request (§10).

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
pull: it follows the report it was acknowledging. That order is not a quirk to design around — an
accepted command "confirms only the request or rule, not the delivery of any report", so the
acknowledgement neither acknowledges nor delimits reports and either order is legal. Read the
reports, then the ack. `result=0` is `ACCEPTED`, meaning the whole command was validated and
carried out; it is no longer the only answer a well-formed command can get (§8).

**Two refusals to expect.** A query naming a Payload, Function or record that does not exist
answers `FAILED` and sends nothing. A selector or interval that is fractional, non-finite,
reserved or out of range, an unused parameter left at anything but zero, or a Response target
(parameter 7) left at anything but zero, answers `DENIED` and sends nothing. A wildcard that
matches nothing is still `ACCEPTED` and still answers nothing, which is what keeps the legitimate
empty answer apart from a mistake. A selector left at NaN is still read as the wildcard.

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
  watching only for `ARMED` will think a last-round activation failed to finish. The clause offers
  both readings at exhaustion and this device takes `COMPLETED` (contract §10); which reading each
  row takes is stated there row by row.
- `SINGLE` Functions do end `COMPLETED`, every time, with the pool at zero behind them.

The states this device reports are `DISARMED`, `ARMED`, `ACTIVATING` and `COMPLETED`, plus `ACTIVE`
and `DEACTIVATING` on the dropper's marker-light, whose `CONTINUOUS` run takes 2 s to strike and
1.5 s to go out. On the bomb and the firearm `ACTIVATING` lasts one tick, because those rows
declare no activation duration, so `COMPLETED` follows on the next tick. The diagrams also use
`ARMING` and `INACTIVE`, and this device **never reports either**: arming is simulated as
instantaneous, and `INACTIVE` is the resting state of a Function that cannot be armed, which none
of these is. That is a documented reading, not a race you lost.

## 6. Operations

Send `PAYLOAD_OPERATION_REQUEST`; **the answer is `PAYLOAD_OPERATION_STATUS`, never a
`COMMAND_ACK`.** Correlate on the keys the protocol defines: requester (system, component), session
id, request id. Consequences:

- A resend on a lossy link is safe: a repeat on the same requester (system, component), session
  id and request id is answered **from the record** and does not re-run the operation — the final
  stage, result and recorded `result_time_usec` of a request that has finished, or the current
  stage of one still running. That is the whole point of `<svg>/36-lost-final-status.svg`: the
  Client that missed `COMPLETED` finds out whether the Unit was spent, and ages the answer from
  the time the manager first produced it. `UNKNOWN` + `DUPLICATE` is no longer the universal
  answer: it is kept for a repeat whose other fields differ, and for a key the device still
  recognises but whose outcome it has aged out of its records.
  `<svg>/26-two-clients-with-the-same-request-id.svg` still holds — requester identity makes two
  clients' identical ids distinct.
- A repeat under a recorded key whose `descriptor_revision` or `profile_version` differs from the
  recorded request is not replayed: it is refused `PROFILE_MISMATCH` under its own status key.
- **After `TEMPORARILY_REJECTED` the retry keeps the same key.** A requester that tries a rejected
  request again normally takes a new request id; the one exception is `TEMPORARILY_REJECTED`, whose
  answer leaves the outcome unknown: the resend is the *identical request under the same key*, so a
  copy the device did record is answered from that record instead of running the action twice
  (generic_payload, *Request Resent After No Room*). The bench client applies this to its own
  presses: the press right after a `TEMPORARILY_REJECTED`, repeating the same operation on the same
  row, goes out under the same key, announced `resend ...`; a press that changes anything takes a
  new key, and so does a re-press with another press in between — once anything else was pressed
  the refused request is no longer the newest and the press takes a new key. There is no automatic
  backoff resend — the pause between presses is the backoff.
- **Name the Instance you adopted.** A request whose `instance_epoch` is 0 or is not the current
  epoch is refused `REJECTED` + `STALE_INSTANCE`, and the refusal executes nothing, so an epoch-0
  `ACTIVATE` spends no Unit. The status names `current_instance_epoch`, which is how you adopt
  without a second round trip. Two requests are not refused that way: the probe, which is how you
  learn the epoch in the first place, and a generic stop — a recovery `DISARM` stamped with epoch
  0 still makes the Function safe.
- An arm already satisfied, arriving under a **fresh** key, is accepted rather than reported as a
  duplicate.
- The probe — operation `NONE` — asks for no change and answers the current Instance. Its answer
  is a refusal by design: `REJECTED` + `UNSUPPORTED`, because the protocol rejects `NONE` rather
  than completing it. **Do not read success or failure from a probe**; read
  `current_instance_epoch`. It still stands outside the gates, so it answers the same way under a
  Fail-safe, and it never spends, changes or opens anything.
- `PAYLOAD_OPERATION_CANCEL` is accepted and answered. Naming a live run of a Function that
  declares a cancellation bound, it is answered `CANCELLING` while the device has not decided,
  `CANCEL_REFUSED` at the bound if it still has not, and `CANCELLED` when the decision lands —
  and a decision after the bound still takes effect and is reported. Naming a Function that
  declares no bound, it is answered with the run's current stage and `UNSUPPORTED`, and the run
  carries on. Only the bomb's `command-detonate` declares a bound, so expect `UNSUPPORTED` from
  every other Function.

**One stage is never used, and that is the trap most likely to cost a client a timeout.** The
dialect defines `RECEIVED`, `ACCEPTED`, `EXECUTING`, `COMPLETED`, `REJECTED`, `FAILED`,
`CANCELLING`, `CANCELLED`. This device emits every one of them **except `RECEIVED`**: `ACCEPTED`
at the grant of a run whose Function declares an activation duration, `EXECUTING` while it
occupies that interval, `FAILED` when a fault or a lost Instance ends it, `CANCELLING` while a
cancellation is still undecided. What has not changed is the trap. On a Function with no declared
duration — the bomb's two Functions and both firearm Modes — the grant answers `EXECUTING`
directly, so **waiting for `ACCEPTED` on those rows waits forever**, and `ACCEPTED` is never
required of any device: the sequence diagrams drew it, the protocol does not demand it. The one
other stage you may see is `UNKNOWN`, which is not a stage the device chose but the field left
unset — a repeat whose outcome the device no longer holds is answered `UNKNOWN` + `DUPLICATE`,
with no output fields. What a successful activation looks like depends on the row:

```
no duration declared (bomb both Functions, firearm both Modes)
PAYLOAD_OPERATION_STATUS  op=ACTIVATE stage=EXECUTING  result=UNKNOWN      fn=2 req=1015090717
PAYLOAD_OPERATION_STATUS  op=ACTIVATE stage=COMPLETED result=SUCCESS       fn=2 req=1015090717

duration declared (dropper marker-light, dropper grapple)
PAYLOAD_OPERATION_STATUS  op=ACTIVATE stage=ACCEPTED   result=UNKNOWN      fn=2 req=65877441
PAYLOAD_OPERATION_STATUS  op=ACTIVATE stage=EXECUTING  result=UNKNOWN      fn=2 req=65877441
PAYLOAD_OPERATION_STATUS  op=ACTIVATE stage=COMPLETED result=SUCCESS       fn=2 req=65877441
```

The second block was captured in the post-pass dropper run (§15;
`docs/evidence/payload-protocol-conformance/bench-capture-dropper-runA.log`, steps 5c
and 6.1-6.2). Do not read
`result=UNKNOWN` alongside `EXECUTING` or `ACCEPTED` as an error either — the result field carries
nothing until the stage says so. And do not confuse the `COMMAND_ACK` `result=ACCEPTED` (a command
was accepted) with an operation stage: different message, different vocabulary.

The refusal results, all of them, with what causes each: `STALE_INSTANCE` (the epoch named is 0
or is not current — the status names the current one), `INHIBITED` (an inhibit record holds —
§7), `WRONG_STATE` (a precondition: activating while disarmed, or activating a spent Function),
`UNSUPPORTED` (an operation the addressed Function does not advertise, the probe, and a cancel of
a Function that declares no bound), `PROFILE_MISMATCH` (a repeat whose descriptor fields differ
from the recorded request), `PREEMPTED` (a stop arrived while an activation was running),
`CANCEL_REFUSED` (a cancel whose device decision had not arrived by the declared bound), `EXPIRED`
(a cancel that is not fresh: its own `valid_for_msec` lifetime has run out since its
`request_time_usec`, or its time fields cannot be fresh at all) and `DUPLICATE` (a key still
recognised whose outcome is gone). A final stage names its reason too: `FAILED` carries `FAULT` when a fault ended
the run and `STALE_INSTANCE` when the Instance went away beneath an accepted request. The gate
order is fixed: the epoch check, then capability, then the fault gate, then the inhibit gate
(`ARM` only), then the activation precondition, and the first check that fails is the answer. So a
fault reads `INHIBITED` rather than `WRONG_STATE`, and an unarmed activation reads `WRONG_STATE`.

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
firing through a held window, which is what lets full-auto run six activations in a row. That the
gate is keyed to arming is a permitted reading rather than a shortcut: which operations a record
prevents is a catalogue field, and no catalogue is published (contract §10).

## 8. Stream rules

Installed with `MAV_CMD_SET_MESSAGE_INTERVAL`, answered with `COMMAND_ACK`, removed by sending
interval `-1`, returned to default with `0`. Streamable: `PAYLOAD_INFO`, `PAYLOAD_STATE`,
`PAYLOAD_RESOURCE`, `PAYLOAD_INHIBIT`, `PAYLOAD_MEASUREMENT`, `PAYLOAD_CATALOGUE_STATUS`. The
`PAYLOAD_OPERATION_*` messages are never streamed and no rule applies to them — operation status
answers a request and nothing else.

`<svg>/04-overlapping-streams.svg`, `<svg>/05-…` and `<svg>/06-stream-limits.svg` describe this
device now, with our numbers:

- Overlapping rules resolve **per record**: the shortest matching interval wins and the record is
  emitted once per period with one `report_sequence`. A wildcard plus a single-Function rule no
  longer doubles the rate, and a rule fully shadowed by a shorter one over the same records
  schedules nothing of its own.
- The Bench link's periodic budget is 200 frames per second on the bomb and firearm rows,
  6 on the dropper row, and a wildcard is charged at an
  inventory of four records of each type. An install the schedule cannot take is refused
  `TEMPORARILY_REJECTED` and **changes nothing**: the rules you had already installed stay, and
  the refused one schedules nothing. A full eight-entry rule table refuses the same way instead
  of quietly evicting an entry you installed earlier.
- **A refused Stream rule is an answer, not a retry.** The protocol page asks a Client to narrow a
  wildcard that came back `TEMPORARILY_REJECTED` (*Incomplete Exchanges*), and its worked example
  (*Wildcard Query Too Large*) narrows a one-shot `MAV_CMD_REQUEST_MESSAGE`; the stream-rule page
  (*Stream Limits*) prescribes no recovery for a refused install at all. The bench client takes the
  refusal literally: it installs every rule with `payload_id`, `function_id` and `record` all `0`,
  has no key naming a narrower rule, and pressing the same panel key again repeats the identical
  wildcard and gets the identical answer (`r` is the exception: its refusals advance the state rate
  ladder). The operator is the narrowing agent — they stop asking for a kind the row cannot take,
  and cycle the state rate (`r`) down until the schedule fits. Narrowing is on
  the wire if you want it, and cheap: one Function charges 4 fps where the record-keyed wildcard
  charges 16. Only do not fall back to one rule per Function on the lean row — the dropper's three
  Functions still charge 12 fps against its 6 fps budget, because the wildcard record level pads to
  four records either way, so that fallback is refused again where refusal is routine.
- A rule is suspended whole when the schedule stops fitting, and resumes only when its whole
  reservation fits again. Each suspension and each resumption sends a `STATUSTEXT` — `WARNING`
  for suspended, `INFO` for resumed — at most one per second, so watch for it rather than
  inferring capacity pressure from missing reports. Renewals are outside all of this (§9):
  suspending or removing a rule never stops them.
- A one-shot query is answered out of the budget the schedule leaves spare, never the reserve.
  If its replies would not fit inside the two-second reply window the answer is
  `TEMPORARILY_REJECTED` and nothing at all is sent.
- **The board ticks every 100 ms, so about 10 Hz per Function is the ceiling** on any interval
  you install. A 50 Hz rule is accepted or refused on its budget and then delivers about 10 Hz:
  measure the rate you get before you design around the rate you asked for.

## 9. Keeping state current, and reading its age

`<svg>/11-non-safe-state-kept-current.svg` and `<svg>/10-monitoring.svg` describe what keeps a live
Function fresh. This device implements the Renewal duty: a live Function's `PAYLOAD_STATE` is
repeated at **half its reported `valid_for_msec`**, independent of any rule you installed, with an
inclusive tail of three periods after it leaves the live set, and a quiet boot while nothing is
armed.

A raised **Inhibit record takes the same duty**: every record raised this Instance repeats at that
same half-period cadence, with the same inclusive tail of three periods after it clears. So a
`PAYLOAD_INHIBIT` you never installed a rule for is still on the wire every 500 ms while it holds,
and the only record you will not see at all is one this payload has never raised.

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
the reply as **the device mirroring your `ts1` back unchanged and carrying its own clock in its
`tc1`**, nanoseconds:

```
request   TIMESYNC tc1=0    ts1=4660              (4660 = 0x1234, an arbitrary marker)
reply     TIMESYNC tc1=1784683000000 ts1=4660     (device clock in ns, then the echoed marker)
```

There is no `tc2` field, whatever an older draft of the contract said.

A Client that stamps its own requests owes the library spec two more clauses, which the
bench client implements. The uncertainty taken off a stamp is at least half the round trip
of the exchange it rests on plus an allowance for the drift since it — the bench client
grows its bound at 50 ppm of host time since the answer landed. And a generic stop,
`DISARM` or `DEACTIVATE`, pressed before the first answer lands goes out on the `UNKNOWN`
basis with `request_time_usec` 0, the pair ICD §7 names for a requester with no clock
estimate. Both readings are small on the bench: `EXPIRED` is not yet enforced on this
device (firmware issue #31), so the stamps change the field today, not the answer.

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

A fault landing inside a running Activation ends it: that request reports `FAILED` + `FAULT`
instead of `COMPLETED`, the Unit it spent at the grant stays spent, and the state report that
follows names the Function itself as the cause of the change, with requester pair `0/0`. A fault
that lands between runs fabricates no failure.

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
`<svg>/27-payload-replaced-during-a-request.svg` are the upstream shape of that. Those diagrams, and
diagram 25's probe, refuse a stale-epoch request, **which is now what this device does too**:
`REJECTED` with `STALE_INSTANCE`, epoch 0 included, naming `current_instance_epoch` back so the
Client can adopt. The refusal executes nothing, so an epoch-0 `ACTIVATE` spends no Unit; the one
request that is never refused that way is a generic stop, which acts on the current Instance
whatever epoch it carries. A request the old Instance had already accepted ends `FAILED` +
`STALE_INSTANCE` and is never carried out on the replacement.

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

**No `NONE` probe from the bench client, either.** The protocol has a Client that sends requests
probe an uncertain Instance epoch with a `NONE` request whose refusal names the current epoch
(contract §7, checklist item 15). The bench client never sends one: re-discovery answers the same
question — a moved `instance_epoch`, a restarted `report_sequence` or an unseen Payload in a
`PAYLOAD_STATE` or `PAYLOAD_INFO` rebuilds the catalogue on its own, and the `d` key asks for the
sweep when nothing is streaming. The sweep costs a full `PAYLOAD_INFO` round where the probe costs
one request, and it refreshes the rows a probe would leave stale, which is why the bench takes it.
What the Client does take from every status answering a request it sent is `current_instance_epoch`:
the Function row adopts it — whatever its value, 0 adopting nothing — so the press after a
`STALE_INSTANCE` refusal names the live Instance without waiting for the sweep (contract §12's
saving), and the rejected request is still not carried over to it: the refusal executes nothing
(§11), so the operator decides again on the rebuilt view. Once the row adopts, the rejected request
is no longer the identical request, so a re-press of it takes a new `request_id`: the same-key
resend (§6) is only for a refusal whose status leaves the epoch where it was. This is a deliberate
reading, not an oversight; a maintainer restoring the probe should first name what the sweep misses.

## 14. Diagrams, for a client

The map of all forty-five upstream diagrams against this device is §19 of the contract, kept
there rather than copied here. For this device's own exchanges rather than the upstream pictures,
`docs/communication-patterns/` (start at `index.html`) draws every pattern between a Client and a Payload
Manager over seventeen pattern pages behind an index: the four request shapes, what the device sends unasked, the correlation
key each one hangs on, the requests that are answered with nothing, then one message at a time - which
fields and which enums it carries - and how any of it was shown on the wire. What a client needs out of it:

- **The `ACCEPTED` stage is a drawing, not a promise.** The diagrams show it; the protocol does
  not require it. Logic that waits for `ACCEPTED` hangs on a Function that declares no activation
  duration (§6).
- **A report arriving before its `COMMAND_ACK` is not a deviation**, and never was: the
  acknowledgement confirms the command, not the delivery of a report (§4).
- **These moved onto the match list with the conformance pass**: overlapping streams, stream
  limits and the too-large query, because a record now has one schedule and an over-budget install
  is refused; the `CONTINUOUS`, `INDEFINITE` and activate-without-a-request diagrams, because the
  dropper's marker-light and grapple and the bomb's proximity run those patterns; the restart and
  payload-replaced diagrams, because a stale-epoch request is refused; and lost final status,
  because a resend now returns the recorded outcome.
- **Still not here, so never wait for them**: routers and gateways, events, control arbitration,
  and everything typed-profile — actions, properties, bound services, relays. The *Shared Resource
  Exhausted* diagram is typed-profile as well: it draws `STORAGE_INFORMATION`, and the carrier for
  a shared pool of Units on this device is `PAYLOAD_RESOURCE` (§5).
- The wire-visible halves of the newer rows were captured by the two post-pass
  runs (§15 and contract §17); only `STATUSTEXT` suspension and resume still
  rest on the host suites. Proof named against the host suites is in the
  contract's map.

## 15. A worked session, end to end

The firearm drain, condensed from `bench-capture-firearm-runA.log` (the pool at rest and the
lockout) and `bench-capture-firearm-runB.log` (the drain), which exercises the pool, the lockout,
exhaustion and the refusal vocabulary in one pass. Note the drain log does **not** start at a full
magazine: Run A had already spent one unit, and with faults off nothing reboots the device between
runs, so a client must read the pool rather than assume capacity.

**The transcript below is kept as the pre-pass session it is** — it comes from
the previous feature, and nothing the conformance pass changed moves what it
shows: the pool arithmetic, the lockout, the exhaustion refusal and the stage
vocabulary all re-read the same on the post-pass wire. What this paragraph used
to claim — that the two bench runs in
`docs/evidence/payload-protocol-conformance/bench-capture-conformance.md` were not
run, and that the pass's wire-visible claims rested on the host suites and
nothing else — is closed. They have been run against `db12b82` and came back
green: run A on the dropper row,
`docs/evidence/payload-protocol-conformance/bench-capture-dropper-runA.log` (34
claims, 0 failures), and run B on the bomb row booted twice,
`bench-capture-bomb-surface-runB2.log` (19 claims, 0 failures; the first
attempt `bench-capture-bomb-surface-runB.log` failed 6, all of them harness bugs
against a device that was answering correctly) and
`bench-capture-bomb-cancel-runB.log` (8 claims, 0 failures). On the wire they
confirmed the probe refused `REJECTED` + `UNSUPPORTED` naming the epoch to
adopt; an epoch-0 request refused `STALE_INSTANCE` and executing nothing; a
repeat replaying the recorded `COMPLETED` + `SUCCESS` at the recorded time; a
Function with a declared duration opening `ACCEPTED` → `EXECUTING` →
`COMPLETED` — the marker-light's 2 s start measured 2.002 s, `ACTIVE` held 3 s
on renewal duty alone, the 1.5 s stop 1.501 s through `DEACTIVATING` back to
`ARMED`, no `PAYLOAD_RESOURCE` in the phase — and the `INDEFINITE` grapple
completing twice without the completed lifecycle state; overlapping rules still
one copy per interval; `TEMPORARILY_REJECTED` on an over-budget install with the
installed rules still streaming; `CANCELLING` → `CANCELLED` inside the declared
500 ms bound with `COMPLETED` never appearing for that key; `proximity` acting
unrequested 5.005 s after its arm with `change_source=FUNCTION`; `FAILED` and
`DENIED` command results as a Client reads them; and `TIMESYNC` naming its
requester. So a post-pass `ACTIVATE` of a Function that declares an activation
duration does open with `ACCEPTED` rather than `EXECUTING` (§6) — captured, not
predicted. What still rests on host evidence: `STATUSTEXT` — it appeared in none
of the three runs, because no schedule went short of capacity, so suspension and
resume with their rate-limited texts remain the `stream_capacity` suites' claim.
The answers a Client has to handle stay wider than this one session shows (§6,
§8); the post-pass excerpt after the transcript shows the wider stage ladder.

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

A post-pass counterpart, compressed the same way but with the frame lines
verbatim from `docs/evidence/payload-protocol-conformance/bench-capture-dropper-runA.log`
(steps 5c-5f — the marker-light start and stop; the bracketed stamps are host
arrival, 2.002 s grant-to-completion, 1.501 s EXECUTING-to-COMPLETED stop, `ACTIVE`
held between them on renewal duty):

```
[ 35.054] PAYLOAD_OPERATION_STATUS   op=ACTIVATE stage=ACCEPTED result=UNKNOWN fn=2 req=65877441 sess=1 redep=2 curep=2 tgt=(1,0) reqp=(1,0) cancel_t=0 preempt=(0,0,0)
[ 35.155] PAYLOAD_OPERATION_STATUS   op=ACTIVATE stage=EXECUTING result=UNKNOWN fn=2 req=65877441 sess=1 redep=2 curep=2 tgt=(1,0) reqp=(1,0) cancel_t=0 preempt=(0,0,0)
[ 37.056] PAYLOAD_OPERATION_STATUS   op=ACTIVATE stage=COMPLETED result=SUCCESS fn=2 req=65877441 sess=1 redep=2 curep=2 tgt=(1,0) reqp=(1,0) cancel_t=0 preempt=(0,0,0)
[ 41.063] PAYLOAD_OPERATION_STATUS   op=DEACTIVATE stage=EXECUTING result=UNKNOWN fn=2 req=65877442 sess=1 redep=2 curep=2 tgt=(1,0) reqp=(1,0) cancel_t=0 preempt=(0,0,0)
[ 42.564] PAYLOAD_OPERATION_STATUS   op=DEACTIVATE stage=COMPLETED result=SUCCESS fn=2 req=65877442 sess=1 redep=2 curep=2 tgt=(1,0) reqp=(1,0) cancel_t=0 preempt=(0,0,0)
```

The reusable harness that produced these lines — `bench_capture.py` and its siblings under
`docs/evidence/generic-payload-manager/` — is standard library only, hand-parses v2 frames and validates
every CRC against the generated headers. It is a working reference for the byte-level details this
guide summarises. The post-pass scripts are `bench_capture_base.py` and its six run scripts under
`docs/evidence/payload-protocol-conformance/`; they read the durations out of the payload table, so a
changed duration moves what they expect instead of falsifying the claim.

## 16. The bench client's panel at its pinned size

**The size is 60 columns by 14 rows.** The bench client lays its fixed-region panel out in whatever
terminal it is opened in, and the size the interactive panel's tests hold it to is **60 x 14** —
`client_simulator/tests/test_interactive_run_draws_the_interface.py` draws the run at that size and
pins what the log keeps of it, `client_simulator/tests/test_key_legend_on_screen.py` pins that the
key legend does not fit it. No prose said either thing before this section.

**What 60 x 14 promises** is the four fixed regions — device panel, Function table, last exchange,
stream rates — and whatever the exchange log can keep of the rows left over. At that size the log
keeps one row, its own title row, and loses even that once a state rate is installed and the rates
region adds the device's own bound row.

**The key legend is the region 60 x 14 does not promise.** The legend is a soft region: drawn whole
or not at all, so the tool drops it in silence rather than squeeze the log out from under the
operator. It wants five rows, and 60 columns do not have five to spare until the terminal is 18 rows
tall on a single-Function catalogue — 19 once a state rate is installed, and later still on a device
advertising more Functions. An operator on the pinned size reads the keys here instead:

```
digits select   p cycle Payload   X cancel
A arm   T activate   D deactivate   S disarm
z epoch 0   n bad Payload   r state rate   d re-discover
-i -r -n -m panels   f freeze   t timesync   q quit
```

**Those are the panel's own four rows** — what `legend_rows()` in
`client_simulator/src/bench_client/keymap.py` hands the screen when the screen has room for them,
copied here so a 60 x 14 operator has the keys written down somewhere. The offline self-check
(`--check`) proves the legend the tool prints covers every key the map holds; this page is a copy of
those rows, so a key added to the map means a line added here too.

## 17. The checklist

1. Generate the dialect from the pin; do not hardcode ids or `crc_extra`.
2. Assert DTR, then drain the backlog burst before measuring any rate.
3. Discover with `PAYLOAD_INFO`; ignore the zero manifest digest.
4. Read `activation_pattern` before designing anything else.
5. Expect `EXECUTING` and `COMPLETED`; never wait for `ACCEPTED`. It appears only on a Function
   that declares an activation duration, and the bomb and firearm Functions declare none.
6. Deduplicate per-Function copies on `report_sequence`.
7. Never treat a countdown of zero as ready — wait for `CLEAR`.
8. Wait for `CLEAR` before arming a different Mode.
9. Age reports by `valid_for_msec`; stale is not a state.
10. Watch `manager_epoch` for your rules and `instance_epoch` for the Payload; a restarted
    `report_sequence` means a new Instance.
11. Name the epoch you adopted. Epoch 0 is stale: a request carrying it is refused
    `STALE_INSTANCE` and executes nothing, and only a generic stop is exempt.
12. A resend returns the recorded stage, result and time — not a `DUPLICATE` — so a lost final
    status is recoverable. Read the replay before you retry anything.
13. If signing is on, sign everything: silence, not an error, is what an unsigned frame gets.
14. Measure the rate you get, not the rate you installed: the board's 100 ms poll caps one
    Function at about 10 Hz.
15. Read the probe as `REJECTED` + `UNSUPPORTED` and take `current_instance_epoch` from it — not
    success or failure. The bench client itself never probes; it re-discovers (§13).
16. Watch for the capacity `STATUSTEXT` (`WARNING` when a rule is suspended, `INFO` when it
    resumes) rather than inferring capacity pressure from gaps in a stream.
17. Name a target that exists. A request with `payload_id` or `function_id` 0, or naming a
    Payload or Function the board does not present, is refused `REJECTED` + `INVALID_TARGET`
    and executes nothing — even when its epoch is also stale. Two silences read differently:
    a target pair naming another device gets no status because the request is not this
    board's, and a requester key carrying a 0 — in `requester_system_id`,
    `requester_component_id` or `session_id` — gets no status because none could be matched
    to it, so a client that sends component 0 asks inaudibly.
18. Read a refused wildcard Stream rule as arithmetic that will not change: repeating it repeats
    the same answer. The bench client never narrows one — no key installs a rule for one
    Function — so the operator narrows by choosing which kinds the row is asked for at all (§8).
