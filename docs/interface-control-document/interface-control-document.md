# Interface Control Document — the simulated Payload

This is the contract for the Teensy 4.0 bench device that simulates a Payload speaking the
MAVLink-M generic payload protocol over the bench link. It is what a drone-side effort is
built from. It states what the device sends, what it accepts, what it deliberately does not
send, and the readings of the dialect that this device chose. Where a later change would
break a Client, that is noted.

Names follow `GLOSSARY.md`: Payload Manager, Payload, Function, Mode, Client, Activation,
Replenishment, Instance, Inhibit record, Stream rule, Renewal duty, Manager epoch, Bench
link, Safe separation timer, Fail-safe, Private function, Display label.

Source of truth for behaviour is the payload manager module
(`payload_manager_firmware/lib/payload_manager/`).
This document records what its fourteen implementation tickets
decided; the bench captures that backed them are under
`docs/evidence/generic-payload-manager/`. It also records what the
payload protocol conformance pass decided — tickets 01–16, now closed on GitHub, each read against
`docs/evidence/payload-protocol-conformance/` and
`deps/mavlink-military/docs/en/services/generic_payload.md`. Every behaviour that pass changed or
added is named here with the section of that page which requires or permits it; §10 lists the
places where the page only permits what this device does, with the clause that permits it.

**If you are writing the Client rather than the firmware**, read
`docs/client-interface-guide/client-interface-guide.md` first: same contract, ordered by what a client does, with the
flows checked against captured hardware. The map of the forty-five upstream sequence diagrams is
§19 of this document; the diagram files are tracked under
`docs/sequence-diagrams/generic_payload_sequences_svg/`. This document stays the
authority when the two disagree.

---

## 1. Dialect pin and header generation

The dialect has two halves, each a pinned checkout under `deps/`. The generation step identifies
each half by its commit and by the content hash of the definition file it reads, so a generated
header's provenance can be re-checked:

| Half | Repo | Commit | Definition file (git blob) |
| --- | --- | --- | --- |
| Military dialect | `Dronecode/mavlink-military` | `6375c3447c08ee41efc4803d4533af6d64478c8c` | `deps/mavlink-military/military.xml` — `f2398fd6aa7354c1e126bf2404cd69d93019ff56` |
| Standard half | `mavlink/mavlink` | `4e2d89b80930fcf03b5f55b50adffa43547e1157` | `deps/mavlink/message_definitions/v1.0/common.xml` — `241061a383bf9de7d00504b87f1ba21a334b8842` |

Regenerate the headers with:

```
./scripts/generate_dialect.sh        # or: make dialect
```

The script checks both halves of the pin against the actual checkout before generating and
refuses to run if either differs; `ALLOW_UNPINNED_DIALECT=1` overrides it only when the pin
is being moved deliberately. Output goes to `deps/generated/include/mavlink/v2.0`, which the
build adds to its include path.

Neither half's definitions come from the installed pymavlink: pymavlink now supplies only the
generator, not the definitions, so a clean clone generates the same dialect whatever library
version is installed.

**Headers are generated, not committed.** A clean clone with both submodules initialised needs
no manual step beyond that one command, and the build stops with that command named if the
headers are missing. The standard half is mainline `common.xml`, and the military dialect reaches
its standard messages — heartbeat, command, time synchronisation, file transfer, component
metadata — through the generated base-include chain (`military` → `common` → `standard` →
`minimal`), so nothing extra is generated to use them. See ADR-0003.

A follow-on effort that needs dialect headers of its own — the Python bench client, for
instance — must generate them from the same two pins: the installed client library does not bundle
the generated dialect.

## 2. Identity and addressing

| Item | Value |
| --- | --- |
| System id | 2, statically configured |
| Component id | 190, statically configured |
| Payloads presented per image | one |
| Components per Payload | one, presenting every Function of that Payload |
| Gateway or router on the bench link | none: one drone paired with one Payload |

The ids are statically configured because MAVLink assigns none at runtime and the dialect's
`MAV_CMD_DO_SET_SYS_CMP_ID` is unfinished and absent from the generated headers. The device
is both manager and Executing Component, so it never addresses a separate executing
component. See ADR-0001.

`HEARTBEAT` is sent at 1 Hz with `MAV_TYPE_GENERIC`, `MAV_AUTOPILOT_INVALID`, base mode 0 and
`MAV_STATE_ACTIVE`. Its `custom_mode` mirrors activation state as a convenience for a generic
ground station and never as an authority.

**Heartbeat mirror rule.** Each Function reports its own ladder position in its own
`PAYLOAD_STATE`. One heartbeat cannot show two Functions, so where the Functions of the
Payload differ, `custom_mode` carries the most advanced activation state across them —
most advanced by **ladder position**, not by codeword number: the codewords do not rise
with the ladder (`ACTIVE` is 90 while `INACTIVE` is 102 and `DEACTIVATING` is 105), so a
numeric maximum is not a ladder order. The ranking is `DISARMED < ARMING < ARMED <
INACTIVE < DEACTIVATING < ACTIVATING < ACTIVE < COMPLETED`, with `UNKNOWN` and any
unrecognised value lowest. The core exports the one rule
(`payload_manager_most_advanced_activation_state`); the board's led follows that call and
is indication, not protocol. A Client that needs per-Function state reads
`PAYLOAD_STATE`, not the heartbeat.

## 3. Payload configuration table

One firmware image presents one Payload, chosen at compile time. Each row carries the
identity, the Functions, and per Function its type, activation pattern, capability flags,
Display label, validity period and device waits, plus the Payload's resource pool capacity and
burst size, its safe separation duration, its fault row and its Bench link capacity numbers.

### Payload rows

| | Firearm | Bomb | Dropper |
| --- | --- | --- | --- |
| `payload_id` | 10 | 11 | 12 |
| `payload_label` | `firearm` | `bomb` | `dropper` |
| `payload_category` | `PAYLOAD_CATEGORY_EFFECTOR` | `PAYLOAD_CATEGORY_EFFECTOR` | `PAYLOAD_CATEGORY_DELIVERY` |
| Resource id | 1 | 1 | 1 |
| Pool capacity | 30 (the magazine both Modes share) | 1 (the single Store unit) | 8 (items to release) |
| Replenishment epoch at start | 1 | 1 | 1 |
| Safe separation duration (arm delay) | 5 s | 30 s | 2 s |
| Functions | 2 | 2 | 3 |
| Fault row (bench data) | gap 4–15 s, self-clear hold 3 s | gap 5–20 s, self-clear hold 5 s | gap 6–25 s, self-clear hold 4 s |
| Default unsolicited intervals | all zero | all zero | all zero |

The `payload_id` distinguishes the three types, so a log says which Payload produced it
without knowing what was flashed.

**The arm delay is device data, not a dialect constant.** The duration in the table above —
`pm_config.safe_separation_duration_usec`, per Payload type — is the whole definition of the arm
delay. The core holds no duration of its own. The legacy `ESAD_SIM_ARM_DELAY_SETTING` setting code
(=3) existed only to fill `ESAD_STATE.arm_delay_setting` and went with the ESAD state module, so no
ESAD setting code travels on the connector and no value here is read from the dialect. A duration of
0 opens no window.

### Function rows

| Payload | `function_id` | Function | `function_type` | Pattern | Capability flags | Label | Validity | Burst |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Firearm | 1 | semi-auto | `CARGO_DISPENSING` | `MULTIPLE` | 511 | `semi-auto` | 1000 ms | 1 round |
| Firearm | 2 | full-auto | `CARGO_DISPENSING` | `MULTIPLE` | 511 | `full-auto` | 1000 ms | 5 rounds |
| Bomb | 1 | command-detonate | `VENDOR_DEFINED` | `SINGLE` | 511 | `command-detonate` | 1000 ms | 1 unit |
| Bomb | 2 | proximity | `VENDOR_DEFINED` | `SINGLE` | 511 + `SELF_ACTIVATING` | `proximity` | 1000 ms | 1 unit |
| Dropper | 1 | release | `CARGO_RELEASE` | `MULTIPLE` | 511 | `release` | 1000 ms | 1 item |
| Dropper | 2 | marker-light | `ILLUMINATION` | `CONTINUOUS` | 412 | `marker-light` | 1000 ms | none |
| Dropper | 3 | grapple | `CARGO_GRIPPER` | `INDEFINITE` | 408 | `grapple` | 1000 ms | none |

The base mask 511 is `RESOURCE(1) | INHIBIT(2) | MEASUREMENT(4) | ARM(8) | ACTIVATE(16) |
RESET(32) | SELF_TEST(64) | DISARM(128) | DEACTIVATE(256)`. Bomb proximity reports 1023. The
dropper's marker-light reports 412 (`MEASUREMENT | ARM | ACTIVATE | DISARM | DEACTIVATE`) and its
grapple 408 (`ARM | ACTIVATE | DISARM | DEACTIVATE`): neither advertises `RESOURCE`, because
*Operations* answers "Not used" in the resource column for the `CONTINUOUS` and `INDEFINITE`
patterns and a finite pool of Units does not describe a thing that runs. No
Function advertises `PROTECTIVE` (see ADR-0007), and the bomb's proximity is the only
**Self-activating** Function.

Every Function advertises `DEACTIVATE` because the dialect requires it of a Function that can
report `ACTIVE`, or whose discrete Activations can be stopped while they run, whatever starts
them: a Client can then always make it safe or stop it from `PAYLOAD_INFO` alone.

A burst size of 0 in the configuration reads as 1, so a Function that never heard of the field
spends one unit.

### The capability profile bound to a Function

Each row binds one capability profile to its first Function — the minimum content that proves
the mechanism (issue #36): one action with a `lifecycleEffect`, one writable integer property
and one read-only string property, exactly as the catalogue document lists it (§14) and as
steps 10 to 12 of *Processing Order* resolve a `PROFILE` request against it. The other
Functions bind no profile, and a `PROFILE` request to them resolves to "no bound profile
declares that identifier" — `UNKNOWN_ACTION`, not a blanket refusal (§7).

| Payload | `profileId` | `profileVersion` | actionId / bindingId / lifecycleEffect | propertyId / read / write binding | value |
| --- | --- | --- | --- | --- | --- |
| Bomb — command-detonate | `com.teensy-mavlink.bomb` | 1 | 1 / 1 / `activate` | 2 / 2 / 3, `integer` 1–8, boots 3; 3 / 4 / read-only `string` | the string is the row's factory-programmed output setting, deliberately over 64 bytes so reading it answers `OUTPUT_TOO_LARGE` |
| Firearm — semi-auto | `com.teensy-mavlink.firearm` | 1 | 1 / 1 / `arm` | 2 / 2 / 3, `integer` 1–5, boots 2; 3 / 4 / read-only `string` | the string `firearm-semi-auto-A02` reads whole |
| Dropper — release | `com.teensy-mavlink.dropper` | 1 | 1 / 1 / `deactivate` (a profile stop) | 2 / 2 / 3, `integer` 1–8, boots 1; 3 / 4 / read-only `string` | the string `dropper-release-A01` reads whole |

Each row's action carries a different effect so the move is shown to be row data, and the
action is reported exactly as the generic operation its effect names would be (§7). The
writable property's current value is Instance state: a written value belongs to the Instance
and the next Instance boots the row's initial again. No action on the shipped rows declares
an `inputSchema` or a `resultSchema`, and no row declares an action's own `cancelResponseMsec`
(a cancel of a profile action in flight is therefore `UNSUPPORTED`, §7).

The same profile binds three events to that Function (issue #33) — the completion of an
Activation run and the seeded fault's landing and clearing — as profile eventIds 1, 2 and 3
with report-role bindings 5, 6 and 7. The eventScope is the sending component's own
component id, § Event Bindings' default and 190 on every row, so the composed wire ids are
3187671041, 3187671042 and 3187671043; §14 gives the frame's shape and the third served
document, `EVENTS.metadata`, defines the three under those ids.

### Device waits on a Function row

Five waits, each in microseconds, each scaled by the same bench factor that compresses the Safe
separation timer (`pm_config.bench_time_scale`; 1.0 is the truth a payload table carries, 0 reads
as 1), so a Payload row sets its own timings and a compressed bench run changes one field. The
dialect fixes no device wait, so these numbers are the device's own: they exist so that the
answers which depend on an interval having passed are reachable at all, on the bench and in a
test. None of them may be slept through: the injected clock is what proves each one.

| Field | What it times | What 0 means | Rows that set it |
| --- | --- | --- | --- |
| `activation_duration_usec` | On `SINGLE`, `MULTIPLE` and `INDEFINITE`, the length of the action itself. On `CONTINUOUS`, the time the device takes to get operation *started* — not the length of the run, which a stop ends. | The run opens at the grant and closes on the first tick strictly later than the grant. | marker-light 2,000,000 (start latency), grapple 750,000 |
| `stop_duration_usec` | How long the device takes to get a `CONTINUOUS` Function's operation *stopped* after a stop request, measured from the request's receipt. Read only by the `CONTINUOUS` pattern. | The device stops it as the request is processed, so the stop completes at receipt. | marker-light 1,500,000 |
| `self_activation_delay_usec` | How long, once a **Self-activating** Function has arrived at a state it may act from, the simulated device takes to act on its own account. Read only where `SELF_ACTIVATING` is advertised. | The Function is held still: it never acts unless it is asked. | bomb proximity 5,000,000 |
| `cancel_response_usec` | The `cancelResponseMsec` this Function declares for its generic operations: how long after receiving a `PAYLOAD_OPERATION_CANCEL` the manager owes the requester an answer. *Cancellation* puts the number on the declaration and fixes no value. | The Function declares no cancellable generic operation. | bomb command-detonate 500,000 |
| `cancel_decision_usec` | How long the simulated device takes to answer a stop request for a cancellable operation, measured from the cancel's receipt. Without a wait of its own the declared bound is never crossed. | The device answers as the cancel is processed, so the manager answers `CANCELLING` at receipt. | none — `cancellation_bound` drives it from a modified row |

Bomb `command-detonate` is the only Function on the shipped rows that declares a cancellation
bound, so it is the only cancellable one. A cancel naming another Function's run is answered with
that run's current stage and result `UNSUPPORTED`, because the served catalogue carries no
cancel-response declaration (issue #35) the declaration is the row and those rows declare none. That is not the same as being
unstoppable: *Stops* ends every outstanding operation a stop conflicts with "whether or not that
operation is declared cancellable", so a `DISARM` or `DEACTIVATE` still ends any run and reports it
`CANCELLED` with `PREEMPTED`.

### The Bench link numbers on a Payload row

*Querying and Streaming Reports* gives each output path "a configured budget for periodic
reports, a reserve for command, protocol, change-driven, and safety-relevant traffic, and a
maximum inventory of every record type a wildcard can select". This manager drives one output
path, the Bench link, so its row carries the numbers:

| Field | Unit | Shipped rows | What it is |
| --- | --- | --- | --- |
| `bench_link_periodic_budget_fps` | complete frames per second | 200; the dropper row 6 | The periodic slice the whole schedule must fit inside. Before a positive interval is accepted the worst-case load of the whole schedule is computed against it; over budget the answer is `MAV_RESULT_TEMPORARILY_REJECTED` and every existing rule is unchanged. The dropper row ships 6 fps so the runtime suspension (§6) is reachable on the bench: two 400 ms rules fit (5 fps), and an interval-`0` install — which the check cannot charge, because its rate is the row's default — trips the budget on the next tick and suspends with a `STATUSTEXT`. |
| `bench_link_max_wildcard_inventory` | records of each record type | 4 | The worst case a wildcard is charged at — the inventory a wildcard may select, not the count that happens to exist right now. |
| `bench_link_reply_window_usec` | microseconds | 2,000,000 | The window a one-shot query must fit its replies within, charged against the spare budget; 0 reads as 2 s. |

The load is counted per record at the interval that record resolves to, so a rule fully shadowed
by a shorter rule over the same records adds nothing and a suspended rule is charged nothing.
**The reserve is not a field and carries no number.** It is what the periodic budget leaves over.
Command acks, protocol frames, change-driven reports, safety-relevant traffic and the Renewal duty
are outside the schedule by construction, so they are never charged against the budget and
suspending or removing a rule never stops them. A one-shot reply is charged against the spare
budget only, never the reserve, and a solicited `PAYLOAD_CATALOGUE_STATUS` is the documented
exception: a single frame of protocol traffic, which the reserve carries.

## 4. Private Function types

Both bomb Functions report `PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED` (65534). Every Private
function arrives with that same codeword, and the dialect says the catalogue entry names the
private definition with a reverse-domain `privateTypeKey` — the catalogue this device now
serves over read-only File Transfer (§14). The keys are fixed here and the served document
carries them:

| Payload | Function | Reverse-domain key |
| --- | --- | --- |
| Bomb | command-detonate | `com.teensy-mavlink.command-detonate` |
| Bomb | proximity | `com.teensy-mavlink.proximity` |

The key is on the wire inside the served catalogue document (`payload_catalogue.json`, §14)
as the `privateTypeKey` of each bomb Function. It is the value a Client matches to know what
the codeword means, and a Client that does not recognise it treats the Function type as
unknown even if it knows another private definition. The firearm and dropper use standard
types and need no key, and their served Functions carry none.

*No organisation domain for these keys is recorded anywhere else in this repository; this
document is where they are fixed.*

## 5. Inhibit records and the countdown measurement

The served catalogue carries these identifiers too; this document fixes them and stays the
source of truth for what the document says.

| `inhibit_id` | Record | `inhibit_reason` | Linked measurement | Why it carries that reason |
| --- | --- | --- | --- | --- |
| 1 | Safe separation timer | `LOCKOUT` (7) | id 1 while the window exists | Arming is held not by a fault but by the window after separation; the dialect's countdown affordance is the record plus a linked remaining-time measurement. |
| 2 | Link loss | `COMMUNICATION` (5) | none (`measurement_id` 0) | The Bench link being down is a comms condition, and it holds until the link returns rather than counting down. |
| 3 | Fault | `HEALTH` (2) | none | The seeded fault the device injects. A self-clearing fault reports `inhibit_state` `ACTIVE` (51); a Fail-safe reports `FAULT` (60), the dialect's own way of telling a Client this one holds until restart rather than counting down. |

| `measurement_id` | Meaning | Kind | Role |
| --- | --- | --- | --- |
| 1 | Remaining time on the Safe separation timer, in seconds | `DURATION_REMAINING_S` (12) | `REMAINING_UNTIL_CLEAR` (51) |

The measurement is linked — `measurement_id` and role filled — only while the window exists.
A `CLEAR` record and the link-loss record carry `measurement_id` 0.

A measurement value is sent only on request or on schedule, so an operator's live countdown
requires the Client to install a Stream rule. That is a property of the dialect, not a
shortcut here.

**Records are Payload-level and filed per Function.** Each inhibit record's report is emitted
under every Function that advertises `INHIBIT`, and each measurement under every Function that
advertises `MEASUREMENT`. All copies of one emission share one `report_sequence`, so a Client
deduplicates on (`inhibit_id`, `report_sequence`) and
(`measurement_id`, `report_sequence`). A record is never filed under a Function selector of
zero: zero means unknown in a report, not payload-level. A record that has never been raised
is absent from pulls, rules and renewals — the device says nothing about it.

**What link loss means on this board.** The MAVLink UART on both Teensies is by default the
USB CDC-ACM virtual port, and a CDC-ACM device-side port cannot see the cable — what it can
see is the host data-terminal signal. The board reads DTR with `uart_line_ctrl_get` on each 100 ms poll
and reports it through `payload_manager_report_link`: set while the host holds the virtual
port open, clear when the host closes the port and on USB reset and disconnect. That is the
honest form of the condition — without a host holding the port no byte flows in either
direction — with two consequences a Client must expect: after a device boot the link-loss
record is raised until the host opens the port, and a peer that opens the port without
asserting DTR reads down, with arming inhibited until it does. The Nucleo's real UART has no
such line state: an unsupported read is skipped rather than reported, so its link-loss record
is never raised.

**Currency is by change, by rule and by Renewal.** Opening and closing a record emits a report
of its own, as any state change does. An installed `PAYLOAD_INHIBIT` rule keeps a raised record
current at the Client's chosen interval, each scheduled copy a fresh observation. And the Renewal
duty renews every record raised this Instance every half validity period, whether or not a rule
names it, so a lost change report is recovered even by a Client that installed nothing and a
window held for its whole duration is never silent (§11). The countdown measurement keeps the
exception it has everywhere else: on request or on schedule only.

## 6. Selectors, commands and the Stream rule table

The dialect fixes the command fields but not how a device reads them, so the convention is
part of this contract.

`MAV_CMD_REQUEST_MESSAGE`, carried on `COMMAND_LONG`:

| Parameter | Selects |
| --- | --- |
| 1 | the requested message id |
| 2 | `payload_id` |
| 3 | `function_id` |
| 4 | the record selector: `resource_id`, `inhibit_id` or `measurement_id`, whichever the named message carries |
| 7 | not used for selection: this manager answers the origin of the request |

**Known deviation, one place: `PAYLOAD_RESOURCE` ignores the record selector.** A pull naming a
`resource_id` this Payload does not have still answers its pool, so parameter 4 selects nothing
for that message today. `PAYLOAD_INHIBIT` and `PAYLOAD_MEASUREMENT` do honour it: a pull for a
record that exists answers it, and a pull for one that has never been raised answers nothing,
which is the absence §5 defines. Captured on hardware; see §15.

`MAV_CMD_SET_MESSAGE_INTERVAL`, carried on `COMMAND_LONG` — the same reading shifted one
place, because parameter 2 carries the interval here:

| Parameter | Meaning |
| --- | --- |
| 1 | message id to stream |
| 2 | interval in microseconds |
| 3 | `payload_id` |
| 4 | `function_id` |
| 5 | the record selector (`resource_id`, `inhibit_id` or `measurement_id`) |
| 6 | unused |
| 7 | response target |

**`0` is the wildcard at every selector level**, in both commands. A Client may leave an
unused selector at NaN, which the dialect says the receiver reads as `0`; every command
parameter is tested for NaN before any float-to-integer conversion.

Streamable reports: `PAYLOAD_INFO`, `PAYLOAD_STATE`, `PAYLOAD_RESOURCE`, `PAYLOAD_INHIBIT`,
`PAYLOAD_MEASUREMENT`, `PAYLOAD_CATALOGUE_STATUS`. The `PAYLOAD_OPERATION_*` messages are
neither queried nor streamed.

Answers, on `COMMAND_ACK`, as *Command Results* maps them:

- `ACCEPTED` — a rule command naming a report this manager can stream, including a wildcard
  that matches nothing, and a one-shot pull that produced no record because the selectors
  matched nothing. An interval of `-1` with valid selectors is `ACCEPTED` even when that entry
  is already absent or its target has gone.
- `UNSUPPORTED` — a message id outside the streamable payload reports and
  `COMPONENT_METADATA` (which `REQUEST_MESSAGE` does answer, see below), and a command this
  manager does not know on either carrier.
- `COMMAND_LONG_ONLY` — a command this manager knows arriving on `COMMAND_INT`. It changes
  nothing, so the retry is the Client's.
- `DENIED` — a selector or an interval that is non-finite, fractional, reserved or out of
  range; an unused parameter left at anything other than the permitted zero, or NaN where the
  command allows it; a Response target (parameter 7) left at anything other than zero. Nothing
  changes. NaN is still read as the wildcard, and is tested before any float-to-integer
  conversion.
- `FAILED` — a query, or a rate other than `-1`, naming a Payload, Function or record that does
  not exist. Nothing is sent. A selector tuple that is valid but answers the empty set stays
  `ACCEPTED`, so "no such record" reads differently from "nothing to say".
- `TEMPORARILY_REJECTED` — the worst-case load of the whole schedule, with the candidate rule
  in place, exceeds the Bench link's periodic budget; or the rule table is full; or a one-shot
  query's replies would not fit the spare budget inside the reply window. Existing rules are
  unchanged, and a refused query sends nothing.

The names above are `MAV_RESULT` entries: every `COMMAND_ACK.result` is read in that
space, and `PAYLOAD_OPERATION_RESULT` (§7) arrives only on `PAYLOAD_OPERATION_STATUS`,
never on an ack.

A `PAYLOAD_INFO`, `PAYLOAD_STATE`, `PAYLOAD_RESOURCE`, `PAYLOAD_INHIBIT` or
`PAYLOAD_MEASUREMENT` pull returns exactly one fresh copy per matching record. A selector that
names no Function this Payload has returns nothing rather than a fabricated record.

`REQUEST_MESSAGE` for `COMPONENT_METADATA` is answered too, though that message is not
streamed: `ACCEPTED`, then one `COMPONENT_METADATA` naming the general metadata file
(`mftp:///COMPONENT.metadata`) with its CRC32; the file lists the served catalogue and the
events metadata file and is fetched over File Transfer (§14). It has no selector level, so
parameters 2 through 7 must all be the permitted zero or NaN; a non-zero one is `DENIED` and
sends nothing.

A `PAYLOAD_CATALOGUE_STATUS` pull carries its correlation key in command parameters 4 and 5 —
`request_id` and `session_id`, whole numbers in 0–16777215, NaN read as 0 — and the one status
it answers echoes that key unchanged, beside the requester pair. A streamed or startup status
was asked by nobody and carries 0 in both. A key that is fractional, negative or above the
range is `DENIED` and sends nothing.

The rule table:

- Key: (message id, `payload_id` selector, `function_id` selector, record selector). Two
  different tuples are two rules; the same tuple replaces what it found rather than
  accumulating a second stream.
- Interval `0` resolves at emit time against the Payload type's own default for that report
  (`pm_config.default_interval_usec`). The bomb and firearm rows leave every default zero, so
  restoring the default silences there. The dropper row gives `PAYLOAD_STATE` a 500 ms default,
  so an interval-`0` install on that row restores a stream rather than silence — and because the
  install-time check charges the candidate at its own interval, a zero interval joins the
  schedule at the default rate unchecked: on the next tick the capacity pass sees the real load
  and suspends whole rules, with the `STATUSTEXT`, until it fits again. Giving a Payload type a
  default stream is a data change.
- Interval `-1` removes the identical entry and answers `ACCEPTED`, even when that entry is
  already absent or its target has gone.
- A wildcard installs a rule across every matching Function and record. Where several rules
  match one record, the shortest interval wins and the record has **one** schedule
  (*Querying and Streaming Reports*): the shorter rule's visit emits the record and the longer
  rule holds it back, so an overlap is never a second copy and never a second
  `report_sequence`.
- The table is fixed at eight entries, which is a capacity and not part of the contract. A
  positive install into a full table answers `TEMPORARILY_REJECTED` and evicts nothing, so a
  Client never loses a rule it installed earlier and never has to guess which one went (see
  §10).
- The schedule is recomputed on every tick. A fall in the configured capacity suspends whole
  rules — broader wildcards before narrower, most recently installed first among equals — and a
  rule resumes only when its whole reservation fits again; each suspension and each resumption
  sends a rate-limited `STATUSTEXT`, at most one per second.
- The table is walked on every tick, so a rule change takes effect without a restart. The
  first scheduled report comes one interval after the install, and every scheduled report is a
  fresh observation with its own `report_sequence` and observation time.
- **The board ticks every 100 ms, so about 10 Hz per Function is the ceiling on any rate a
  Client installs.** A 50 Hz rule on one Function is accepted or refused on its budget and then
  runs at about 10 Hz, because nothing can be observed more often than the poll that observes
  it. Measured on the bench: an installed 50 Hz `PAYLOAD_STATE` rule delivered 10.0 Hz.
- A streamed `PAYLOAD_CATALOGUE_STATUS` carries no request key and is broadcast: requester and
  target 0.

Only the long command carrier is accepted. Commands the manager knows are `REQUEST_MESSAGE`
and `SET_MESSAGE_INTERVAL`.

## 7. Operations

Accepted generic operations: `NONE` (the probe, which asks for no operation and answers the
current Instance), `ARM`, `DISARM`, `ACTIVATE`, `DEACTIVATE`, `RESET`, `RUN_SELF_TEST`.
Anything else is answered unsupported, and a generic operation the addressed Function does not
advertise is answered unsupported too.

**`PROFILE` is resolved, not refused.** A `PROFILE` request names its meaning by identifier —
an action or a property, a binding, and the description (`descriptor_revision`) and profile
version it takes its meaning from — and the manager resolves it against the capability profile
bound to the addressed Function in the row (§3), the same data the served catalogue document
lists. A resolved action moves the Function exactly as the generic operation its
`lifecycleEffect` names would: the bomb's action 1 (`activate`) runs like `ACTIVATE`, the
firearm's (`arm`) like `ARM`, the dropper's (`deactivate`) is a profile stop, with the step-9
exception *Stops* gives and steps 8 and 10 checked as usual. A property read answers with the
value's RFC 8785 serialisation in the status `output` field, and a write takes one as its
`input`; the manager writes the canonical form itself on the output side, and the input side
is checked against the grammar the bound schemas make possible — canonical integers within the
declared bounds, no leading zero, no `+`, no fraction (`"1.0"` is `INVALID_INPUT` like
anything else that is not the serialisation). A malformed shape is condemned at step 6, a
wrong description at step 10, anything that does not resolve at step 11, and input that does
not validate at step 12; none of those refusals has a side effect. The bench Client still
speaks only generic operations — resolution is on the wire, not yet in the Client's own
requests.

**The probe is a refusal, and it stands outside the gates.** *Processing Order* step 6 rejects
`operation = NONE` with `UNSUPPORTED`, and the same section's "steps 5 to 13" sentence reports
that as stage `REJECTED`: a probe answers `REJECTED` + `UNSUPPORTED`. That is not a failure.
*Instance Changes* sends the probe precisely so that "the status answering it names the current
epoch", and a Client reads `current_instance_epoch` rather than a success. There is no operation
for it to need a capability, and it reads without changing, so neither the fault gate nor the
inhibit gate reaches it: a probe answers the same way under a Fail-safe, spends no Unit, changes
no state and opens no Safe separation window. The record rules apply to it like everything else,
so a repeat under the same key is answered from the record and not re-checked.

An operation request is answered with `PAYLOAD_OPERATION_STATUS`, never with a
`COMMAND_ACK`. Both directions of the exchange are correlated on the keys the protocol
defines. `PAYLOAD_OPERATION_CANCEL` is accepted and answered.

- A repeated request carrying the same requester (system, component), session id and request
  id is answered from the **record** and does not re-run the operation: the current stage of a
  request still running, or the final stage, result, `output` and `result_time_usec` of one
  that has finished — the recorded `output` is a completed profile read's, replayed even after
  the property has been written again. That is what a Client that lost the final status
  resends for, and a replay is aged
  from the time the manager first produced the answer, not from the replay. A request is
   recorded as soon as it passes steps 1 to 3, whether or not any status was sent for it, and a
   repeat under a recorded key is neither executed nor re-checked. A repeat whose
   `descriptor_revision` or `profile_version` differs from the recorded request is the exception:
   it is refused `REJECTED` + `PROFILE_MISMATCH` under the repeat's own status key, so it never
   shadows the answer of the request it repeats. `UNKNOWN` + `DUPLICATE` is
  kept for the two cases *Repeated Requests and Records* gives it: a field other than the key
  differing, or a key still recognised whose outcome is no longer held (see §10).
- A request is matched before it is judged, and a miss is silence, not refusal (steps 1 to 3).
  A `target_system`/`target_component` pair naming someone else is not this manager's to
  answer: the request is ignored without a status (step 1). And a requester key carrying a 0 —
  in `requester_system_id`, `requester_component_id` or `session_id` — gets **no status at
  all**, "because no status could be matched to it" (step 3); such a request is not recorded
  either, since recording starts once step 3 passes. A Client that cannot name itself gets no
  `INVALID_TARGET` back, and the silence reads differently from a refusal: nothing on the wire
  carries the request's id.
- A request naming a target that is not there is refused, not ignored (steps 6 and 7): a
  `payload_id` or `function_id` of 0 is `INVALID_TARGET`, and so is a `payload_id` that is not
  this Payload's (this manager presents one Payload, §3, so any other names a Payload that does
  not exist) or a `function_id` with no entry in the row. The answer is `REJECTED` +
  `INVALID_TARGET` under the request's own key echoing the request's own ids, and it executes
  nothing — no state change, no Unit, no window. It sits behind the record rules: a request
  that already passed steps 1 to 3 is recorded, so a repeat of a refused request answers its
  recorded refusal rather than being re-checked.
- A new request whose `instance_epoch` is 0 or does not match the current Instance is refused
  `REJECTED` + `STALE_INSTANCE` (step 8), with the named epoch echoed beside
  `current_instance_epoch`. The refusal executes nothing. **Epoch 0 counts as stale**, so a
  Client must name the Instance it adopted. A generic stop is the step-8 exception *Stops*
  names: it "acts on the current instance whatever `instance_epoch` it carries", and "a stop
  that carries epoch 0 acts on the current instance", so a recovery `DISARM` stamped with epoch
  0 still makes the Function safe. A request the old Instance had already accepted ends
  `FAILED` + `STALE_INSTANCE` when the Instance goes away beneath it, and is never carried out
  on the replacement.
- A request that is not fresh is refused `REJECTED` + `EXPIRED` (step 9) and executes nothing:
  `request_time_usec` 0, `time_basis` `UNKNOWN`, `valid_for_msec` 0 or greater than 60000, or
  age past `valid_for_msec` on an evaluable basis. A generic stop is the step-9 exception
  *Stops* gives: it is "rejected only when its lifetime has demonstrably ended", so it may
  carry `request_time_usec` 0 with `time_basis` `UNKNOWN` — the pair a requester with no clock
  estimate sends — and a lifetime over 60000 ms is clamped to 60000 rather than refused,
  though it must still be nonzero. This manager keeps no separate clock-error tolerance, so a
  stamp in the future is not refused, on this answer or the cancel's.
- An arm that is already satisfied, arriving under a fresh request key, is accepted rather
  than reported as a duplicate. An action that arms is not: the repeat of a state already
  reached is the generic operation's answer, and the action gets `WRONG_STATE` — "since its
  input would not be applied" — from `ARMED`, `COMPLETED` or any other state but `DISARMED`.
  The same split holds of an action that activates a continuous Function already `ACTIVE`.
- `ACTIVATE` requires the addressed Function to be armed; otherwise it is refused with a
  wrong-state result.
- Gate order: the operator-control gate (step 5, `NOT_IN_CONTROL`), then the step-6 shape
  check (operation `NONE`, a `PROFILE` request
  condemned by its shape — both or neither of `action_id` and `property_id`, a zero
  `binding_id`, or `input_len` past 64 — and a generic operation carrying profile
  structure, whose nonzero `profile_version`, `action_id`, `property_id` or `binding_id`
  reads `UNKNOWN_ACTION` and whose nonzero `input_len` reads `INVALID_INPUT` (issue #48;
  a stop included, since *Stops* excepts it at steps 8 and 9, not at the shape check)),
  then the target check (steps 6 and 7,
  `INVALID_TARGET`), then the epoch check (step 8 — checked of a `PROFILE` request, profile
  stop included, whose only exception remains the generic stop's), then the freshness gate
  (step 9, `EXPIRED`, whose stop exception covers a profile stop too), then the descriptor
  check (step 10, `PROFILE_MISMATCH`, on `PROFILE` requests alone — a generic request's
  `descriptor_revision` is echoed, not compared, outside the repeat rule), then the
  capability check (`UNSUPPORTED` for a generic operation, `UNKNOWN_ACTION` at step 11 for a
  `PROFILE` one that does not resolve, `INVALID_INPUT` at step 12 for input that does not
  validate), then the property read and write — a read observes, so no gate holds it, and a
  write waits only behind an outstanding run — then the fault gate (every operation but the
  probe and the property read and write), then the inhibit gate (`ARM` and an action that
  arms), then the Activation precondition. A refusal is
  answered at the first check that fails. So a fault reads `INHIBITED` rather than `WRONG_STATE`,
  an unarmed Activation reads `WRONG_STATE`, a request naming an absent target reads
  `INVALID_TARGET` even when its epoch is also stale, and the probe reads `UNSUPPORTED` even
  when it addresses function 0 — step 6 answers the operation half before the target half is
  reached. The operator-control gate is **inert until the manager has received a system-manager
  `CONTROL_STATUS`** (§14): with none received it refuses nothing, so a bench that sends none sees
  none of the order shift. Once one has arrived, a request from a system the control protocol does
  not let act is refused `NOT_IN_CONTROL` before every check below it — a stop (generic or by
  an action), a cancel, a profile property read, and a request from a component of the
  manager's own system are exempt, and a special controlled
  operation (a generic `ARM` or `ACTIVATE`, an action that arms or activates, or a protective
  `DISARM`/`DEACTIVATE`, generic or by an action) is refused from
  any system but `gcs_main`.
- Arming refused inside the Safe separation window, or while link loss is raised, answers
  `REJECTED` with result `INHIBITED` and the holding records co-issued under the requested
  Function. A fault refuses every generic operation but the probe, `RESET` included — a
  Fail-safe that would accept a reset could be commanded back into action — with the same
  shape.
- A stop arriving while the addressed Function is Activating ends that operation as
  preempted. `DEACTIVATE` and `DISARM` both act as that stop: deactivate leaves the Function
  armed, disarm takes it to disarmed. The preempted status rides the Activation's own key with
  stage `CANCELLED` and result `PREEMPTED`, naming the cause and, where the stop came over the
  link, the sender; the stop itself is answered separately under its own key.

**Cancellation has room to exist.** A `PAYLOAD_OPERATION_CANCEL` naming a live run of a Function
that declares a bound answers by that bound, measured from the manager's receipt of the cancel:
`CANCELLING` while the device has not decided, `CANCEL_REFUSED` at the bound if it still has not,
`CANCELLED` once the decision lands — and a decision after the bound still takes effect and is
reported. A Function that declares no bound (§3) is not cancellable: the cancel is answered with
the target's current stage and result `UNSUPPORTED`, which changes nothing and leaves the run
running. No profile action on the shipped rows declares its own `cancelResponseMsec` (that
declaration would be the action's, in the catalogue), so a cancel naming a profile action in
flight answers `UNSUPPORTED` like an operation not declared cancellable. A cancel naming a request with no record at all gets no status, because no status could
be matched to it. Every answer rides the target request's own key and echoes the cancel's
`request_time_usec`.

**Every result this manager can put on the wire.** A result is only meaningful beside the stage it
rides, so the stage is named with it:

| Result | Stage it rides | What causes it |
| --- | --- | --- |
| `SUCCESS` | `COMPLETED` | A run that finished as its pattern declares, an arm that took effect, a reset or self-test accepted. |
| `UNKNOWN` | any non-final stage, and the released-key `DUPLICATE` | The result carries nothing until the stage says so. A Client must not read it as an error beside `ACCEPTED` or `EXECUTING`. |
| `STALE_INSTANCE` | `REJECTED`, and `FAILED` | Refused at step 8 when the named epoch is 0 or not current; and the final result of a request the old Instance had accepted when the Instance goes away beneath it. |
| `INVALID_TARGET` | `REJECTED` | Refused at steps 6 and 7: `payload_id` or `function_id` is 0, or the addressed Payload or Function does not exist — a `payload_id` other than this Payload's, or a `function_id` with no entry in the row. Executes nothing, and answers before step 8, so a stale epoch beside an absent target reads this. |
| `NOT_IN_CONTROL` | `REJECTED` | Refused at step 5, once the manager has received a system-manager `CONTROL_STATUS` naming a controlling GCS (§7, §14): the requesting system is not `gcs_main` (nor a `gcs_secondary` member for a non-special request), and the request is not exempt. A stop (generic or by an action), a cancel, a profile property read, and a request from a component of the manager's own system are never refused for control, and a special controlled operation — an arm or activate, generic or by an action, or a protective `DISARM`/`DEACTIVATE`, generic or by an action — is refused from any system but `gcs_main`. Never reported while no `CONTROL_STATUS` has been received, so a bench that sends none never sees it. |
| `INHIBITED` | `REJECTED` | An active or indeterminate inhibit record holds the operation — arming inside the Safe separation window or under link loss — or the fault gate is raised. |
| `WRONG_STATE` | `REJECTED` | An Activation precondition: the Function is not armed, or the pool has spent it. And the answer *Lifecycle Preconditions* gives an action where the generic repeat of a reached state would complete: an action that arms a Function not `DISARMED`, or an action that activates one already `ACTIVE`. |
| `UNSUPPORTED` | `REJECTED`, and the run's current stage for the named cancel | A generic operation the addressed Function does not advertise; the probe (`operation = NONE`); a cancel naming a run whose Function declares no cancellation bound — a profile action in flight included, no shipped row declaring one — which answers with the target's current stage, as the enum entry says. A resolved `PROFILE` action whose effect the Function does not advertise answers this too, exactly as the generic operation it mirrors would. |
| `UNKNOWN_ACTION` | `REJECTED` | The generic step-6 answer for an operation carrying a nonzero `profile_version`, `action_id`, `property_id` or `binding_id` — a generic operation needs only `operation`, its profile fields zero (issue #48) — and the `PROFILE` answers of steps 6 and 11: a request whose shape is wrong (both or neither of `action_id` and `property_id`, or `binding_id` 0), and one whose action, property or binding no bound profile declares — including an id of the wrong kind, a binding the matched item does not carry or whose role does not fit (a write on the read-only string), and any `PROFILE` request to a Function with no profile bound. Before issue #36 every `PROFILE` request answered `UNSUPPORTED` here; that blanket refusal is gone. |
| `INVALID_INPUT` | `REJECTED` | The generic step-6 answer for a nonzero `input_len` — a generic operation carries no input, and even `{}` is two bytes (issue #48) — and the `PROFILE` answers of steps 6 and 12: `input_len` past the 64-byte field, and input that is not the RFC 8785 serialisation of a value the declared schema accepts — a malformed or out-of-range integer write, or input carried for an action that declares no `inputSchema`. No side effect: the next read shows the old value. |
| `OUTPUT_TOO_LARGE` | `COMPLETED` | A profile read whose value validated but whose canonical form does not fit the 64-byte `output` field — reading the bomb's factory-programmed string is the reachable case. `output` is not defined; the value is not truncated onto the wire. |
| `PROFILE_MISMATCH` | `REJECTED` | A `PROFILE` request whose `descriptor_revision` is 0 or not the current descriptor, or whose `profile_version` is not the version of the profile that declares the requested id (step 10); and a repeat under a recorded key whose `descriptor_revision` or `profile_version` differs from the recorded request. |
| `DUPLICATE` | `UNKNOWN` | The two cases *Repeated Requests and Records* keeps it for: a field other than the key differs, or the key is still recognised and its outcome is no longer held. |
| `PREEMPTED` | `CANCELLED` | A stop arrived while the Function was Activating, and ended that run. |
| `CANCELLED` | `CANCELLED` | A cancel of a cancellable run, decided inside the declared bound. |
| `CANCEL_REFUSED` | the run's current stage | The device had not decided by the declared bound. The run keeps running; a later decision is still reported. |
| `EXPIRED` | `REJECTED`, and the run's current stage | Refused at step 9 when a request is not fresh: `request_time_usec` 0, `time_basis` `UNKNOWN`, `valid_for_msec` 0 or greater than 60000, or age past its lifetime — a generic stop only when its lifetime has demonstrably ended. And the answer to a cancel that is not fresh, judged by its own `request_time_usec`, `time_basis` and `valid_for_msec`, carried on the target's current stage. |
| `FAULT` | `FAILED` | A fault landed inside the run. |

Changing which Mode the operator input drives is a local act on the device: it changes no
Function's arming and emits nothing at all, which is why a Mode change can never arm or
disarm anything.

## 8. Activation, the resource pool and Replenishment

A resource is one pool scoped to the Payload and its Instance, identified by `resource_id` —
not a per-Function quantity. Spending through one Mode empties what the other Mode has to
draw on. The pool report is emitted under every Function that advertises `RESOURCE`, so a
Function-scoped query always answers, and the Client deduplicates on the resource id.

- An accepted `ACTIVATE` spends its Units at the grant and opens a run (state `ACTIVATING`, a
  fresh pool report, `result` `UNKNOWN`). The run then occupies the row's
  `activation_duration_usec` (§3), scaled by the bench factor, and the stage sequence follows
  from that one number:
  - **duration 0** — the grant answers `EXECUTING` and the run closes on the first tick strictly
    later than the grant. This is what the bomb's two Functions and both firearm Modes do.
  - **duration non-zero** — the grant answers `ACCEPTED`, the first tick strictly later than the
    grant but still inside the interval answers `EXECUTING`, and the close answers `COMPLETED` +
    `SUCCESS` on the first tick strictly later than the end of the interval. This is what the
    dropper's marker-light and grapple rows do.
  `RECEIVED` is never used. Reporting `ACCEPTED` at all is latitude, not a requirement: see §10.
- Where a closed run leaves the ladder depends only on the pool it draws on: `COMPLETED` once
  that pool is spent, `ARMED` while Units are left. **Which reading each Function row takes** —
  bomb `command-detonate` and `proximity` (`SINGLE`, one-Unit pool) always end `COMPLETED`,
  because every spend is the last; firearm `semi-auto`, firearm `full-auto` and dropper
  `release` (`MULTIPLE`) return to `ARMED` after each Activation until the spend that empties
  the pool, which ends `COMPLETED`; dropper `grapple` (`INDEFINITE`) never reports `COMPLETED`
  at all; dropper `marker-light` (`CONTINUOUS`) draws no Unit and rests only where a stop puts
  it. The pattern clause permits either reading at exhaustion (§10).
- A `CONTINUOUS` Function reads the same field as the device's start latency, not as the length
  of the run: `ACTIVATE` completes once operation has started, the Function reports `ACTIVE`
  while it runs, and `DEACTIVATE` completes once operation has stopped, having reported
  `DEACTIVATING` across the row's `stop_duration_usec`. A stop that ends it leaves `ARMED` if it
  stays armed and `DISARMED` if the stop took the arming with it. It draws no Unit and gets no
  pool report.
- An `INDEFINITE` Function's interval is the length of the action: the action ends, the run ends
  with it, and the next request starts a whole new action. That pattern never reports `COMPLETED`
  — `PAYLOAD_ACTIVATION_STATE` says so of an `INDEFINITE` Function — because a Function that can
  be repeated without limit is not spent by acting. `grapple` answers a repeated `ACTIVATE` with
  `SUCCESS` each time and stays `ARMED`.
- A run that a **cancellation or a fault** ends leaves the Function where a completion would have
  left it: `COMPLETED` once the pool it draws on is spent, `ARMED` while Units are left. A
  **stop** does not: it ends the run and lands the Function where the stop asks, which is the
  reading recorded in §10. The Unit spent at the grant stays spent in every case, because neither
  a cancellation nor a stop is a Replenishment.
- A full-auto Mode spends its configured burst from the one shared pool in a single
  Activation. Against a partly-filled magazine it spends what is left rather than refusing or
  overspending, so the count lands at zero and the run completes the magazine.
- Exhaustion is reported as the exhausted state with a zero remaining count.
- Only a changed replenishment epoch replenishes a spent unit — never a reset and never a
  state change. The board's observation of the loaded store arrives as configuration
  (`pm_config.resource_replenishment_epoch`, beginning at 1; 0 means unknown); the core
  compares it at every tick and inbound message, refills on a change, and lifts `COMPLETED`
  Functions to `DISARMED` — the resting state permitted for a Function that can report `ARMED`
  (§10). Completion yields only to Replenishment. The refill itself emits
  nothing; the renewal of the changed state carries it to the wire.
- A pool report carries capacity, remaining count and replenishment epoch.
- Emptying the pool does not move a Function that merely shares it: an idle Mode stays
  `ARMED`, reads `EXHAUSTED` from the pool report, and has its Activation refused naming
  exhaustion.

## 9. Time basis, freshness and signing

Reports use the instance-monotonic time basis (`PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC`) backed
by the device uptime clock. Every state, inhibit and measurement report carries
`observation_time_usec`, `time_basis` and `valid_for_msec`, so a Client ages a report from the wire
alone and needs no real-time clock on the device. `TIMESYNC` is answered only for an initial request — `tc1` zero —
and the answer follows the field convention `common.xml` states for a response: `tc1` carries
the device clock, converted to nanoseconds, and `ts1` mirrors back the request's `ts1`. A
`TIMESYNC` with `tc1` already filled
is the Client's echo and is not answered. Captures taken before that decision recorded the two
fields the other way round.

The standard half from mainline carries two more `TIMESYNC` fields — `target_system` and
`target_component`, extensions appended after `ts1` — that the installed pymavlink copy this
device built against before the swap did not have. The answer sets them to the system and
component ids of the request it is answering, so a reply reaches its requester. A Client that
decoded `TIMESYNC` positionally as the two-field `tc1`/`ts1` frame must decode it with the
generated headers, or read the two extra fields only when the frame is long enough to carry them.

Freshness is the Client's to compute. A stale `ACTIVE` inhibit record means hold, never
readiness; readiness is a fresh report showing `CLEAR`.

**Signing sits behind one switch that is off** (`pm_config.signing_enabled`; see ADR-0006).
For a bench run it is one build-time setting — `CONFIG_PGM_SIGNING_ENABLED`, default off,
which raises the table field for that image; no table edit is needed and a table that
declares signing keeps it either way. The same switch signs outbound traffic and arms the
rule that drops unsigned inbound frames, so a receiver can never silently discard the only
traffic the bench produces: while off, every unsigned frame is accepted; while on, only
`SETUP_SIGNING` passes unsigned and a dropped frame gets no answer.

Signing timestamp rules:

- The signing clock shares the report clock basis. The signing timestamp is fed from the same
  instance-monotonic microsecond clock that stamps `observation_time_usec`, and never moves
  backwards; the library's per-packet increment keeps wire timestamps strictly rising within
  one clock reading. There is one time source on the device.
- **The freshness window depends on the units the device chooses: six seconds, not a minute.**
  The library's new-stream check is `inbound + 60 * 100000 < local`, so with microsecond ticks
  the window is 6 s. The library comment's minute holds only for one particular choice of
  tick. Tested at 7 s (rejected) and at the exact 6 s edge (accepted).
- **A counter starting near zero against a peer at wall-clock time is rejected outright, not
  judged stale.** The device's uptime counter meets `OLD_TIMESTAMP` at the new-stream check and
  the stream never establishes, so every later frame meets the same rejection: the link stays
  closed until the two bases agree. The rejection is diagnosable through `last_status`, never
  silent. A bench peer must therefore share the instance-monotonic basis, or signing stays off
  — the default. The device's own receiver is not stranded in the other direction, because the
  check only refuses frames older than its local clock.
- Key material is a placeholder the integrator fills (`bench_secret_key`, 32 bytes in the board
  layer). No well-known bench key is invented and no assignment mechanism is assumed.
- This MAVLink keeps channel state per translation unit: the core wires its own view of
  `MAVLINK_COMM_0` so its pack calls sign, and the board wires the parsing view to the same
  signing state.

## 10. Deliberate readings a maintainer could "fix" by accident

Each of these is a choice, not an oversight. The dialect could be read the other way.

| Reading | Why it stands |
| --- | --- |
| A Function that is stopped after its Activation spent the last unit stays `ARMED` (after `DEACTIVATE`) or `DISARMED` (after `DISARM`), not `COMPLETED`. | A stop ends the run, not the spend. The dialect's `COMPLETED` entry could argue the spent item makes it completed; this device reports the arming the stop asked for. The unit stays spent, because a stop is not a Replenishment, and the next Activation is then refused with a wrong-state result naming the exhausted condition. |
| An Activation against a dry pool refuses with `WRONG_STATE`, not `INHIBITED`, and co-issues a `PAYLOAD_RESOURCE` report naming `EXHAUSTED` beside it. | The pool is not an inhibition record. The same shape answers the completed, spent Function. |
| A burst against a partially-filled magazine spends what is left. | One control action, one count change, and the magazine lands at zero rather than refusing a request the hardware could partly satisfy. |
| A `PAYLOAD_STATE` or `PAYLOAD_INHIBIT` rule due on the same tick as a Renewal takes the renewal's copy as its scheduled observation: one report on the wire, and the rule's schedule advances. | The safety duty must not be skipped for a Client's schedule, and the report is a fresh observation either way. The renewal wins the slot, for both halves of the duty. |
| The Renewal duty's "every `PAYLOAD_INHIBIT` that the catalogue lists" is read over the three records this manager names itself — the Safe separation timer, link loss and the seeded fault. | The served catalogue (issue #35) lists exactly these three records, and this document (§5) is the source of truth for that list; the duty covers them and nothing else. The alternative — no record renews because no catalogue lists any — left the law's clause without a subject while the safety reason for it, silence being no evidence that an inhibition is clear, applied unchanged. |
| At the end instant of the Safe separation window the countdown reads exactly `0.0` beside an `ACTIVE` record with the arm still refused: zero grants nothing. | The window closes on the first tick strictly later than its end, and the refusal gate reads the record's state, not the raw clock, so a stale or lost report cannot falsely signal readiness. |
| The bench Client answers a Stream rule refused `TEMPORARILY_REJECTED` by **repeating the identical wildcard**, not by narrowing it. | *Incomplete Exchanges* does tell a Client that "A wildcard answered with `TEMPORARILY_REJECTED` is narrowed, for example to one function, rather than repeated", and it is a clause about a **query**: its worked example (*Wildcard Query Too Large*) narrows a `MAV_CMD_REQUEST_MESSAGE`, and the stream-rule page (*Stream Limits*) prescribes no Client recovery at all beyond "refused and changes nothing". The Client installs every rule at the full wildcard and has no key naming a Function, so the operator is the narrowing agent — they stop asking for a kind the row cannot take and cycle the state rate down — and the arithmetic says the fallback would not help anyway: on the dropper row (§3, 6 fps, the maximum wildcard inventory 4) a record-keyed wildcard charges 16 fps, and one rule per Function charges 12 (three Functions, each still padded to four records at the record level), so it is refused again on the very row where refusal is routine. Only a Function-level rule (4 fps) or a full-selector rule (1 fps) fits on an otherwise empty schedule (the 1 Hz state rule already charges 4 of the 6 fps), and the 6 fps the row ships is a bench number set so these capacity answers stay reachable (§3), not a limit the drone's own link has. Recorded from the documentation audit, issue #126. |
| A same-key repeat with a re-stamped `request_time_usec` (and `time_basis`) replays the recorded outcome, **not** the `UNKNOWN` + `DUPLICATE` the table's letter gives: the repeat comparison excludes both time fields. | *Repeated Requests and Records* compares "every field" against the recorded request, its only field-level exception the `input`/`input_len` handling, and *Processing Order* step 9 tests both time fields — so the letter of the table answers a re-stamped resend `UNKNOWN` + `DUPLICATE`. The field is the requester's creation time, so the natural resend — created when it goes out — carries a fresh stamp and the two differ on every genuine repeat; under the letter even the recovery the page itself describes — "an identical resend sent to recover a lost final status" — would have to carry the original stamp to get its outcome back. The replayed outcome is never contradictory, being the recorded answer to the same request, so the exclusion only gives a Client that reuses a key a stronger answer than the letter would. Recorded from the documentation audit, issue #129. |

Two readings the earlier tickets logged here are gone, because the device now does what the
dialect asks rather than reading it the other way: overlapping rules resolve to one schedule per
record at the shortest matching interval, and a full rule table refuses instead of evicting. A
maintainer restoring either is restoring the departure, not the original design.

### Latitude the protocol page only permits

Each entry below is a place where this device does one of several things the protocol allows. None
is a departure. The clause that permits it is named so that the next reader does not have to work
out whether a behaviour is a bug, a choice, or a rule.

| Latitude taken | The clause that permits it |
| --- | --- |
| `ACCEPTED` is reported at the grant of a run with a non-zero duration. | Never mandated. *Operations* fixes the success of each pattern as "`COMPLETED` with `SUCCESS` when the action finishes" and says nothing that requires a grant stage; *Processing Order* only bars a refusal after "`ACCEPTED` or `EXECUTING` has been reported". The sequence diagrams draw `ACCEPTED`, and that drawing is the whole of it. This device emits it, and a Client must not wait for it. |
| A report may precede the `COMMAND_ACK` for the command that asked for it. | § Command Results: "An accepted command confirms only the request or rule, not the delivery of any report." The command-level acknowledgement neither acknowledges nor delimits reports, so this ordering is legal and the diagrams' opposite ordering is equally legal. It is not a deviation in either direction. |
| The last Unit of a `MULTIPLE` Function ends that Activation `COMPLETED`, rather than holding the Function `ARMED`. | § Operations, activation-pattern table: after the last unit, "`ARMED` while the function stays armed and `COMPLETED` once it is not". The clause offers both readings; this device takes `COMPLETED`, row by row as §8 states, and the diagram drew the other one. |
| A Replenished Function lifts from `COMPLETED` to `DISARMED` rather than to `INACTIVE`. | *Stops* and `PAYLOAD_ACTIVATION_STATE` key the resting state off whether the Function can be armed: `DISARMED` is the safe state of an armable Function, `INACTIVE` that of one which cannot. Every Function on the shipped rows advertises `ARM`, so `DISARMED` is the permitted reading — and the reason `INACTIVE` is never reported here. |
| The catalogue answers `AVAILABLE` with revision 1 and the served document's CRC32, and the definition manifest digest stays all zero. | § Discovery: the status carries the digest, and a Client "uses the runtime reports even when the catalogue is unavailable". The manifest itself is still unfilled (issue #35 serves the catalogue document, not a definition manifest), so an all-zero digest is not a hash a Client has seen, and the `PAYLOAD_INFO` fallback stays the documented path rather than a workaround. |
| `PAYLOAD_INFO.descriptor_revision` is 1 for every Function, in every epoch. | The revision counts changes to a Function's descriptor within its Instance epoch, and this descriptor table is compile-time constant, its served catalogue byte-stable for the epoch (issue #35), so there is never a change to count. Zero reads as unknown; 1 is the value a Client holds for the life of the device and sends in operation requests, where the §7 `PROFILE_MISMATCH` repeat rule compares it like any other. Since issue #36 the number is Instance state, not a macro: it starts at 1 with each Instance, `PAYLOAD_INFO` reports it, and step 10 compares a `PROFILE` request's `descriptor_revision` against it — the field a generic request carries is still only echoed (that half is still #3's decision; #48 enforced step 6's structure fields alone). |
| The Inhibit gate stays keyed to arming: a held record refuses `ARM`, and nothing else. | § Processing Order step 13 refuses an operation "when an active or indeterminate inhibition prevents it **and its catalogue entry lists the operation in `prevents`**". Which operations a record covers is therefore catalogue data, and the served catalogue carries no `prevents` list (issue #35 serves identity, inhibit records and measurements), so there is still none to consult. This sits against the evident intent of *Request Refused by an Inhibition*, which refuses an `ACTIVATE` under an active interlock, so it is recorded here rather than passed over. |
| The per-Function waits `stop_duration_usec` and `cancel_decision_usec` exist at all. | The page fixes the answers that depend on them — *Stops* completes a `CONTINUOUS` stop once the operation "has stopped", *Cancellation* answers `CANCEL_REFUSED` at the declared bound — and fixes no device wait. Without a wait of their own, "has stopped" is the instant of the request and the bound is never crossed, so neither answer could be demonstrated anywhere. `cancel_decision_usec` is set on no shipped row, so the refusal at the bound is proven at the seam only. |
| A `payload_id` that is not this Payload's is treated as a Payload that does not exist, and refused `INVALID_TARGET` like the Function half. | Step 7 refuses "`INVALID_TARGET` when the addressed payload or function does not exist". The manager presents one Payload (§3), so the only `payload_id` that exists here is the row's own; a Client naming another is addressing a Payload this Instance has never presented. The reading is forced by the single-Payload design, but the alternative — answering any nonzero id as if it named the present Payload — is not excluded by the page, so it is named. |
| A Function with `cancel_response_usec` zero declares itself not cancellable and answers `UNSUPPORTED`. | § Cancellation step 6 answers `UNSUPPORTED` for "a generic operation that is not declared cancellable", and the declaration is "the `cancelResponseMsec` that the action, or the `genericOperations` entry, declares" — a catalogue field. The served catalogue carries no cancel-response declaration, so the row is the declaration. Bomb `command-detonate` (500,000 µs) is the only cancellable Function on the shipped rows; the other six declare 0 because the simulation models no device that has to be stopped mid-action on them. Not cancellable is not unstoppable: a stop still ends their run `CANCELLED` with `PREEMPTED`. |

## 11. Renewal duty and unsolicited traffic

- A Function in `ARMING`, `ARMED`, `ACTIVATING`, `ACTIVE` or `DEACTIVATING` renews its state
  report at no more than half the validity period its own report carries — the same datum the
  Client ages the report against.
- Any change-driven report re-anchors the duty at the moment of the change.
- A Function that leaves those conditions keeps renewing the new state for at least three
  validity periods and then goes quiet. The tail deadline is inclusive: the last renewal lands
  at exactly three validity periods past the change.
- The tail applies only to a Function that was live. A Function disarmed since boot has no
  renewal duty, so a disarmed Payload emits nothing unsolicited beyond the heartbeat.
- Inhibit records take the same duty. Every record raised this Instance epoch renews at no more
  than half the validity period — the shortest one among the copies it is filed under, since a
  copy is stamped with its own Function's `valid_for_msec` and the shortest-lived copy is the one
  that would go stale first. On every shipped row that is 1000 ms, so 500 ms.
- The record's duty is open while it is held and for the same three-period tail after it clears,
  so the `CLEAR` of a lost close report reaches the Client too and then the record goes quiet. A
  record never raised renews nothing: the device still says nothing about a condition it never had.
- This half of the duty is the reason silence is never evidence that an inhibition is clear. A
  Safe separation window held for its whole duration, or a Fail-safe held until restart, puts a
  fresh observation on the wire every half period with no Stream rule installed at all.
- A renewal carries the same content as a change-driven report, never a reduced form.
- Renewals come from the safety reserve — what the Bench link's periodic budget leaves over
  (§3) — and are independent of any Stream rule the Client installed, so suspending, refusing
  or removing a rule never stops them.
- Unsolicited intervals default to zero, so startup, change and renewal are the only
  unsolicited traffic. A per-type default field is retained in the configuration table, so
  giving a Payload type a default stream stays a data change.
- The startup announcement is the named "startup" traffic: one `PAYLOAD_CATALOGUE_STATUS` and
  each Function's `PAYLOAD_INFO`, broadcast just after init (*Discovery*: sent "after startup
  and whenever they change"). The descriptors are compile-time constants and the served
  catalogue is byte-stable for the manager epoch, so "whenever they change" never fires and
  the announcement is the whole duty; a Client that never asks still discovers the Payload.

## 12. Instance epoch, Manager epoch, restart and persistence

- The **Instance epoch** (`instance_epoch`) is persisted, and every new value is greater than
  every value seen before across restarts, a power cycle included. Where storage holds nothing
  yet, the first value issued is 1. Reports from before a restart and after it never mix under
  one Instance epoch.
- The **Manager epoch**, reported in `PAYLOAD_CATALOGUE_STATUS.manager_epoch`, is that value
  snapshotted at device boot. A real device reboot re-initialises the core and moves both. An
  instance-only restart raises the Instance epoch and leaves the Manager epoch alone, so an
  unchanged Manager epoch is the Client's signal that its installed Stream rules survived.
- **After a real restart a Client must reinstall its Stream rules**, because the table is gone
  with the core. It notices by reading `PAYLOAD_CATALOGUE_STATUS` and seeing the Manager epoch
  move. Operation records are forgotten, Functions boot `DISARMED` and report sequences restart.
  An instance-only restart emits nothing for the Functions themselves, so startup reports arrive
  with the Renewal duty; what it does emit is a `FAILED` + `STALE_INSTANCE` status on the own key
  of any request the old Instance had accepted and not finished — `ACCEPTED`, `EXECUTING` or
  `CANCELLING` — which is never carried out on the replacement.
- **Only the Teensy 4.0 has the storage carve.** `payload_manager_firmware/boards/teensy40.overlay` splits the 2 MB
  external quad-SPI NOR (W25Q16, 4 KB erase blocks) — the chip the firmware executes from —
  into `application` (`0x0`–`0x1c0000`) and `settings` (`0x1c0000`, 256 KB), the latter chosen
  as `zephyr,settings-partition`, with ZMS as the settings backend over the flash map. The
  persisted value is `pm/instance_epoch`, a `uint64_t`. The battery-backed register on the
  processor survives a warm reset but not a power cycle, so it is a cache and not the answer.
  Teensy 4.1 and the Nucleo have nothing carved and no settings backend as configured: their
  persist hook stores nothing, so their epoch lives in memory and is lost on a power cycle.
- Two restart modes exist. The default is a real device reboot (`sys_reboot`), which drops the
  bench link and forces the host to re-enumerate — the failure mode an integrator meets first.
  `CONFIG_PGM_RESTART_INSTANCE_ONLY` restarts the device-side Instance only, keeping the
  log and the installed rules so scripted runs stay cheap. A Fail-safe asks for the restart and
  the board's poll performs it after transmitting, so the record and state reports that say so
  reach the log before the link drops.
- Settings storage is a board-layer concern: the core receives the persisted epoch as
  configuration and asks the board to keep it through a hook. The core never reads or writes
  storage, and the board only ever saves from its MAV thread, never from an ISR.
- An operation request naming a stale `instance_epoch` is refused, not answered: `REJECTED` with
  result `STALE_INSTANCE`, echoing the named epoch in `requested_instance_epoch` beside
  `current_instance_epoch` so the Client can adopt without a second round trip (§7). **Epoch 0
  is stale** — a Client must name the Instance it adopted. A generic stop is the exception
  *Stops* names, so a recovery `DISARM` carrying epoch 0 still acts.

## 13. Fault injection (bench-facing)

Faults are bench behaviour, not part of what a drone must implement, but they are visible on
the wire and a Client must handle what they produce.

- Faults are triggered from a seeded timer. The seed is the whole source of randomness and the
  core owns the generator, so the same seed, the same injected clock sequence and the same
  inbound traffic emit the same messages. The core calls no `rand()` and reads no clock.
- Profiles: 0 off, 1 self-clearing, 2 Fail-safe, 3 both in one log — self-clearing first, then
  a Fail-safe. Selection is `CONFIG_PGM_FAULT_PROFILE`, with `CONFIG_PGM_FAULT_SEED` beside it.
  All default to no faults, so an image flashed for a drone is faultless.
- A self-clearing fault expires on its own timer. A Fail-safe holds until restart and refuses
  every generic operation but the probe while it holds (§7: the probe reads, so it answers).
- A fault is expressed across the state axes together, so the three cannot disagree: health
  `DEGRADED` while a self-clearing fault holds and `FAULT` while a Fail-safe holds, `NOMINAL`
  in service; availability `UNAVAILABLE` throughout either and `AVAILABLE` otherwise; plus the
  fault's own inhibit record (id 3). A fault does not move `activation_state` — a Fail-safe
  refuses operations rather than reporting a lifecycle state of its own.
- A fault landing inside an Activation's interval ends that run `FAILED` with `FAULT` instead of
  letting it complete (§8). The Unit spent at the grant stays spent, the Function lands where a
  completion would have landed it, and the state report that follows names the Function itself
  as the change source with requester pair 0 — the change the Function made. A fault that lands
  between runs fabricates no failure for a request that already completed.
- The timer arms on the first tick and re-arms at every restart, each Instance drawing its own
  sequence from the configured seed. A seed of 0 gets a fixed nonzero start. The gap is drawn
  uniformly from the closed range in the payload row.
- `CONFIG_PGM_ARM_DELAY_SCALE_PERCENT` (100 = the truth) scales the arm delay only — that is,
  the Safe separation duration — so a full fault-and-rearm cycle does not cost thirty seconds.
  A payload table carries the truth; a bench run changes one field. A factor of 0 reads as 1.
  The fault timer's own gap and hold are bench data configured outright and are **not** scaled.
- Replay equality is equality of message kind and payload, not of the whole frame: the library
  counts packet sequence numbers per channel for the life of the process, so `seq` keeps
  running across a restart. **A bench-log capture must not compare `seq` across replays.**

## 14. The wire surface

### Sent on the connector

`HEARTBEAT`, `TIMESYNC`, `COMMAND_ACK`, `STATUSTEXT`, `PAYLOAD_INFO`, `PAYLOAD_STATE`,
`PAYLOAD_RESOURCE`, `PAYLOAD_INHIBIT`, `PAYLOAD_MEASUREMENT`, `PAYLOAD_CATALOGUE_STATUS`,
`PAYLOAD_OPERATION_STATUS`, `COMPONENT_METADATA`, `FILE_TRANSFER_PROTOCOL`, `EVENT`,
`CURRENT_EVENT_SEQUENCE`, `RESPONSE_EVENT_ERROR`.

Nothing else. The board transmits the core's emit set and nothing of its own — one transmit
path, no pack or decode call of its own — so no frame of any kind reaches the connector without
passing through the payload manager seam.

### What the conformance pass put on this surface

- **`STATUSTEXT` is now emitted.** It is the manager's one unsolicited standard message: sent with
  no request behind it, when a Stream rule is suspended for capacity, with severity `WARNING`,
  and when a rule resumes, with severity `INFO`, at most one per second — the page's own rate
  limit for the announcement: "the _Payload Manager_ sends a rate-limited `STATUSTEXT` when a
  rule is suspended or resumed" (*Querying and Streaming Reports*). Nothing else sends it.
- **`CANCELLING` now appears**, while a cancellation the manager accepted is still being decided
  (§7).
- **`ACCEPTED` and `EXECUTING` now appear** whenever the addressed Function has a non-zero
  `activation_duration_usec` (§8): `ACCEPTED` at the grant, `EXECUTING` on the first tick later
  than the grant and inside the interval. A Function with a zero duration still answers
  `EXECUTING` at the grant, so a Client must never wait for `ACCEPTED`. `RECEIVED` is still
  never emitted, and neither is any stage-and-result pair the dialect does not declare valid,
  because a receiver discards such a pair and treats the outcome as unknown.
- **Every refusal the manager can make is now reachable.** On `COMMAND_ACK`: `ACCEPTED`,
  `UNSUPPORTED`, `COMMAND_LONG_ONLY`, `DENIED`, `FAILED` and `TEMPORARILY_REJECTED` (§6). On
  `PAYLOAD_OPERATION_STATUS`: `FAILED` — with `FAULT` when a fault ends a run and with
  `STALE_INSTANCE` when the Instance goes away under an accepted request — plus `STALE_INSTANCE`,
  `INVALID_TARGET`, `CANCEL_REFUSED`, `EXPIRED`, `PREEMPTED` and `UNSUPPORTED`, the last of these
  now being the probe's own answer (§7).
- **`PAYLOAD_RESOURCE` is the carrier for a shared Unit pool.** One pool belongs to the Payload
  and its Instance, and the report is filed under every Function that advertises `RESOURCE`, so
  a Client deduplicates on `resource_id` and reads a spend there rather than in
  `PAYLOAD_STATE`, which reads the same before and after each action of a `MULTIPLE` Function.
  The *Shared Resource Exhausted* scene in the diagrams is not this exchange: it draws
  `STORAGE_INFORMATION` beside a `PROFILE` action, and `PAYLOAD_MEASUREMENT_KIND` has no storage
  entry at all, so that scene belongs to typed profile operations and is out of scope here. For
  pool exhaustion the diagram to read is *Multiple-Use Operation*.

**What issue #35 put on this surface.** `COMPONENT_METADATA` is emitted — one frame answering a
`REQUEST_MESSAGE` for it (§6), naming the general metadata file with its CRC32 — and
`FILE_TRANSFER_PROTOCOL` (110) is exchanged both ways: the manager runs a read-only File
Transfer server over two documents it generates from its own build row at init, byte-stable
for the manager epoch. `COMPONENT.metadata` is the general metadata file the exchange names;
`payload_catalogue.json` is the catalogue, carrying the identity of §3, the private type keys
of §4, the capability profile bound to a Function of §3, the inhibit records and the countdown measurement of §5 — the data this document used
to carry alone. `PAYLOAD_CATALOGUE_STATUS` reports that document: state `AVAILABLE`, revision
1, `catalogue_file_crc` its CRC32 (reflected 0xEDB88320, initial 0, no final XOR — the same
number `CalcFileCRC32` answers and what a Client hashes the downloaded bytes against). A Client
that never opens an FTP session sees exactly the old wire: no `FILE_TRANSFER_PROTOCOL` frame
is ever sent unsolicited.

**What issue #36 put on this surface.** The bound profile is now listed in the served
catalogue document — `profileId`, `profileVersion`, and each action's `actionId`, `bindingId`
and `lifecycleEffect` beside each property's `propertyId`, read and write binding ids,
`valueType` and declared bounds — so a Client can build a `PROFILE` request from the document
alone. On the wire the manager now uses the status `output` field: a completed profile read
carries the value's RFC 8785 serialisation, and the bomb's factory string is reachable as
`COMPLETED` + `OUTPUT_TOO_LARGE`. `PROFILE` requests that resolve move the same ladders and
spend the same Units as their generic twins; the refusals §7 now lists
(`UNKNOWN_ACTION`, `INVALID_INPUT`, `PROFILE_MISMATCH` at step 10, `OUTPUT_TOO_LARGE`) all
ride `PAYLOAD_OPERATION_STATUS`. The listing grew the served document — the bomb row's from
542 bytes to 854, both figures as actually served — and the re-read that measured it exposed
a member comma the entry builder had been dropping before `"label"`, fixed with it: the
document parses as JSON now. Its FTP burst is five frames where it was four — a size fact for
any Client that counted frames, not a protocol change.

**What issue #33 put on this surface.** Events bind through the profile and now flow. `EVENT`
(410) goes out on the output path's change-driven reserve when a bound occurrence happens —
an Activation run completing on the Function that carries the profile, and the seeded fault
landing and clearing — broadcast (`destination_system` 0, `destination_component`
`MAV_COMP_ID_ALL`) with the composed wire id: the eventScope, which is the sending
component's own component id (§ Event Bindings' default, 190 on every row), with the profile
eventId — 3187671041, ...42 and ...43 for `activation_completed`, `fault_raised` and
`fault_cleared`. The arguments are the identity arguments first and only — `payload_id`,
`function_id`, `instance_epoch`, little-endian — and the log levels say what kind of
occurrence it is: completion info, landing warning, clearing notice. A Function with no
bound profile sends no events, and a `CONTINUOUS` start-interval close is not a completion.
`CURRENT_EVENT_SEQUENCE` (411) broadcasts at a regular interval (nominally every 3 seconds)
with the latest sequence, even when nothing new has been sent, so a receiver detects lost
events; the first broadcast after a manager init carries the reset flag and no later one
does. The sequence is the sending component's own uint16: increment-before-use, wrapping,
kept across an instance-only restart — events after it carry the new `instance_epoch` in
their identity — and reset only by a manager init. `REQUEST_EVENT` (412) is answered per
sequence over the inclusive requested range (which may wrap): the buffered `EVENT` re-sent
verbatim from the last eight events, or `RESPONSE_EVENT_ERROR` (413) addressed to the
requester with reason `UNAVAILABLE` and `sequence_oldest_available` the oldest buffered
sequence after the requested one, the next to be issued while the buffer holds nothing. The
served documents are three: `EVENTS.metadata` defines the bound events under their composed
ids with their identity arguments; the general file lists it under
`COMP_METADATA_TYPE_EVENTS` (4) beside the catalogue; and the catalogue's profile block
gains `eventScope` and the `events` list of `eventId`/`bindingId` pairs. The bomb row's
catalogue document grew from 854 bytes to 966, both as actually served, and its burst is
six frames where it was five. The bench Client does neither the download nor the event
ask today — it opens no File Transfer session and sends no `REQUEST_EVENT` — so fetching
the documents and consuming events on arrival are both follow-on work.

### Accepted inbound

`COMMAND_LONG` (`REQUEST_MESSAGE`, `SET_MESSAGE_INTERVAL`), `COMMAND_INT` (answered
`COMMAND_LONG_ONLY`, changed nothing), `TIMESYNC`, `PAYLOAD_OPERATION_REQUEST`,
`PAYLOAD_OPERATION_CANCEL`, `FILE_TRANSFER_PROTOCOL` (the read-only server of issue #35; a
request addressed to another component is ignored), `REQUEST_EVENT` (issue #33: the
retransmission request, answered per sequence as §14's exchange describes; one aimed at
another system or component is ignored), and `SETUP_SIGNING` — the only unsigned
frame accepted while signing is on, so an unsigned FTP request is dropped like any other
while signing is on. Anything else is ignored, including an `ESAD_ARMING` that a legacy
Client puts on the connector. `CONTROL_STATUS` (development.xml id 512) is read too, though it lies outside
the generated military dialect: the manager decodes the latest system-manager status from the raw
payload and applies it at step 5 (§7), and — like every frame but `SETUP_SIGNING` — drops it
unsigned while signing is on.

### Deliberately not sent

| Not sent | Why |
| --- | --- |
| `ESAD_STATE`, `ESAD_ARMING`, `ESAD_CONFIG`, and any ESAD-specific frame | The ESAD track lives below the connector (ADR-0002). |
| A status frame of the device's own alongside the generic ones | The generic reports are the state of record; a second one would need deduplicating. |
| The catalogue's `prevents` lists, cancel-response declarations, and a definition manifest | The served document (issue #35) carries identity, functions, inhibit records and measurements — what §3–§5 fix — and not the rest of what the dialect's metadata schema could hold. The gate of §10 and the cancellation declaration of §7 therefore stay keyed to the build row. |
| File Transfer writes and directory surgery — `CreateFile`, `EraseFile`, `CreateDirectory`, `RemoveDirectory`, `SyncFile`, `ListDirectory` and friends | The server is read-only by design (issue #35): it answers the read side over its three documents and NAKs everything else `UnknownCommand`. There is nothing on the device to write into and no tree to walk. |
| Events beyond the bound ones, and event arguments beyond identity | The binding is the gate (§ Events): the rows bind activation completion and the seeded fault's landing and clearing, and the simulation observes no other occurrences worth binding. Bound events carry the identity arguments alone and only notify — the state, inhibit and measurement reports stay the state of record, and no event replaces one. |
| The control status message, operator-control arbitration, the gateway trust list | The manager reads an inbound system-manager `CONTROL_STATUS` and applies it at step 5 (§7), but sends none of its own, implements neither the `MAV_CMD_REQUEST_OPERATOR_CONTROL` handshake nor a trust list, and the bench client sends no `CONTROL_STATUS` — so on the live bench link step 5 never fires. |
| Typed profile traffic beyond the payload-operation binding — bindings carried through another service, and profiles beyond the one each row binds | Issue #36 resolved the `payload-operation` binding: the action, the writable integer and the read-only string each row declares (§3) run over `PAYLOAD_OPERATION_REQUEST` and `PAYLOAD_OPERATION_STATUS`, with the ids and schemas listed in the served catalogue. What stays out is any other binding service — used through that service's own checks, "never through this exchange" — and further profiles, which are row data when a row wants them. |
| `PAYLOAD_OPERATION_*` on a schedule | Operation status answers a request; it is never streamed and no rule can be installed for it. |

**Now expressible, deliberately unimplemented.** The mainline standard half brings seven messages
into the generated dialect that the curated standard copy could not express: the Events family
`EVENT` (410), `CURRENT_EVENT_SEQUENCE` (411), `REQUEST_EVENT` (412) and `RESPONSE_EVENT_ERROR`
(413), and the Component-Information messages `COMPONENT_INFORMATION` (395),
`COMPONENT_INFORMATION_BASIC` (396) and `COMPONENT_METADATA` (397). Of these the device now
implements and emits `COMPONENT_METADATA` (issue #35) and the whole Events family
(issue #33): `EVENT` and `CURRENT_EVENT_SEQUENCE` are sent, `REQUEST_EVENT` is accepted and
answered with `EVENT` or `RESPONSE_EVENT_ERROR`, all described above. What stays absent is
`COMPONENT_INFORMATION` and `COMPONENT_INFORMATION_BASIC`, so the remaining absence is a
choice and not a gap to rediscover. The payload catalogue document and the component metadata
exchange that put `COMPONENT_METADATA` to use are served (ADR-0005, updated), as is the
events metadata document the sequence-tracking and request-for-missed exchange rests on.

**What taking the standard half from mainline did to the wire surface.** It left the set of this
section exactly as it was — no message kind added and none removed — and changed one message's
shape rather than the surface. The one kind this branch did add, `STATUSTEXT`, came from the
conformance pass and not from the swap. Mainline `TIMESYNC` carries the `target_system` and `target_component`
pair of §9, which the standard copy this device built against before the swap did not, so `TIMESYNC`
is no longer the two-field frame it was. A Client that parsed `TIMESYNC` positionally has to be
told, and must decode it through the generated headers as §9 says.

## 15. Deliberate deviations from the dialect

Each of these is a deviation, with its reason. Do not repair one without reading the reason.
What is *not* here is what the protocol page merely permits and this device happens to do: that
is the latitude register in §10, and none of it needs repairing.

| Deviation | Reason |
| --- | --- |
| No ESAD-specific message is put on the bench link at all, and none is relocated to a debug link. | The drone speaks one uniform protocol to any payload, while the arming hardware below the Payload's own boundary keeps a comms spec its manufacturers will not replace. A capture of the connector is therefore a true record of what a drone would see. This board has one UART and routes nothing to a debug link, so the ESAD detail is absent rather than relocated. |
| The `ESAD_LOCAL_REQUEST_EXECUTE` (2) arming request value is dropped, not translated. | It was never part of the upstream `MAVLINK_M_ESAD_ARMING_REQUEST` enum, which defines only `NONE` (0), `ARM` (15) and `DISARM` (51). It was this project's invented third value for "fire, as distinct from arm", and the generic model already says it: `PAYLOAD_OPERATION_ACTIVATE`. |
| Signing is off by default, though the dialect mandates signing for the link. | The dialect explicitly names a bench or simulation as a setup without authentication. Key distribution is out of scope: there is no well-known bench key and no standard assignment mechanism, so requiring signing today would need a secret no mechanism can deliver. |
| The served catalogue is a minimum document, and the File Transfer server a read-only subset of it. | Issue #35 ends the ADR-0005 deferral in its smallest complete form: two generated documents, the read-side opcodes only, one open read session, paths matched on their final segment. The catalogue carries no `prevents` list, no cancel-response declaration and no definition manifest, so the §10 gate, the §7 cancellation declaration and the all-zero digest stand as before; adding those fields later is a document change, not a protocol change. The Client follows the documented fallback of using `PAYLOAD_INFO` until it fetches the document. |
| The bomb's Functions are typed `VENDOR_DEFINED` rather than the standard `ELECTRONIC_SAFE_AND_ARM`. | The generic protocol's own text pins the safe-and-arm function type to single-use activation and ties its disarm path to the ESAD messages, which no longer ride the connector. The private keys in §4 carry the meaning instead. |
| The bomb does not advertise `PROTECTIVE`. | The flag means the armed state protects the vehicle, and its practical effect would cancel the stop semantics chosen for a disarm. The on-the-ground caution wanted from it is already carried by the `SELF_ACTIVATING` flag's own text (ADR-0007). |
| Only the long command carrier is accepted; the integer carrier is answered `COMMAND_LONG_ONLY`. | So a Client can retry once and move on rather than being ignored. |
| `INHIBIT` and `MEASUREMENT` are filed under the Functions the operator's countdown concerns — both bomb Functions, both firearm Modes, the dropper's `release` — and not under every Function on the row: the dropper's marker-light advertises `MEASUREMENT` but not `INHIBIT`, and its grapple neither. | The operator's countdown needs the record plus its linked remaining-time measurement, which is why those two capabilities appear at all in this branch; this reverses an earlier decision to leave both off. A Function that draws no Unit files no pool report, and one that holds no countdown files no Inhibit record. |
| `PAYLOAD_OPERATION_STATUS` is the only answer to an operation request; a `COMMAND_ACK` is never sent for one. | The protocol's own correlation rules: operation status carries the Instance, the stage, the result and the preemption fields a `COMMAND_ACK` cannot. |
| A `PAYLOAD_RESOURCE` pull ignores the record selector of §6: a `resource_id` the Payload does not have still answers its pool. The inhibit and measurement pulls honour it. | Every row here owns one pool with one `resource_id`, so the selector cannot distinguish anything today, and honouring it would only answer nothing where the pool is the true answer. Fix it when a Payload carries more than one pool, not before. Recorded from the hardware capture rather than found in review. |
| `ARMING` and `INACTIVE` are never reported — nor is `UNKNOWN`, which the core never emits, because the simulation always knows its activation state. | `ARMING` is an arming that takes time, and nothing here simulates one: an accepted `ARM` answers `COMPLETED` with `SUCCESS` and the Function is `ARMED` in the same answer. `INACTIVE` is the resting state of a Function that cannot be armed, and every Function on the shipped rows advertises `ARM`. The rest of the ladder is reported: `DISARMED`, `ARMED`, `ACTIVATING`, `COMPLETED`, and `ACTIVE` and `DEACTIVATING` on the dropper's marker-light, whose `CONTINUOUS` run has a real start and stop interval (§8). On the bomb and firearm rows `ACTIVATING` still lasts one tick, because those rows set `activation_duration_usec` to 0 (§3) — a data choice on the row, not a limit of the core, and any row that wants a longer ladder has only to say so. The renewal duty treats all five live states as live and the heartbeat mirror rule (§2) ranks the full ladder, so a row that reports them needs no rule change. Deliberate; confirm with the owner before any "fix" adds a duration a device does not have. |
| `RECEIVED` is the only operation stage never emitted. | The rest of the vocabulary is reachable now: `ACCEPTED` and `EXECUTING` on a Function with a non-zero duration, `FAILED` when a fault or a lost Instance ends a run, `CANCELLING` while a cancellation is undecided (§14). What remains is the reason this row was first written down, and it still binds a Client: on a zero-duration row the first stage of a successful Activation is `EXECUTING`, whose `result` is `UNKNOWN` because the result carries nothing until the stage says so, so **a Client must not wait for `ACCEPTED`**. Distinct from a `COMMAND_ACK` `result=ACCEPTED`, which means a command was accepted. |

## 16. Payload type selection

The Payload type is chosen at **compile time**, by the Kconfig choice `PGM_PAYLOAD_BOMB` /
`PGM_PAYLOAD_FIREARM` / `PGM_PAYLOAD_DROPPER`. One firmware image simulates any of the three
and nothing else changes: the row is the single source of the identity, Functions, patterns,
capability flags, capacity, burst size, labels, device waits, Bench link numbers, arm delay,
default intervals and fault profile.

**The board builds the bomb by default** (`PGM_PAYLOAD_BOMB`), so a build that says nothing
presents the same Payload it always did. The payload type is not runtime-changeable; a fourth
type is a data change plus a choice entry, not new logic.

## 17. Verification status

What has been proven, and how. The board layer is not unit tested: its acceptance is a capture
of the bench link showing the expected message set.

**Proven at the seam** — the payload manager core, host-compiled with an injected clock, run by
`make test` (thirty-one test binaries):

- enumeration of Functions by wildcard and specific selectors, with `PAYLOAD_INFO` content and
  the "selector matches nothing" case; catalogue status with counts, served state and document
  CRC and the unfilled digest;
- the read-only File Transfer server: open, burst to completion, read at offset, `EOF` and
  session NAKs, unknown-path and unknown-opcode refusals; the catalogue document each build row
  generates for itself and the burst concatenates to it byte for byte; the CRC32 check value
  pinned and one number across the document, the status field and `CalcFileCRC32`; the
  `COMPONENT_METADATA` exchange naming the general file; the solicited correlation key echoed
  from command parameters 4 and 5 and gone from the next unsolicited status;
- the bound events (issue #33): a completion, a fault landing and a fault clearing each put
  their `EVENT` on the wire from the change-driven reserve — composed id, first-then-rising
  sequence, broadcast destination, identity arguments with the current `instance_epoch`, and
  the completion's own status and state report unchanged beside it; an unbound Function
  completes silently; `CURRENT_EVENT_SEQUENCE` arrives on the 3-second interval and not
  before, carrying the latest sequence and the reset flag on the first broadcast only;
  `REQUEST_EVENT` re-sends a buffered `EVENT` verbatim, answers a range per sequence, meets an
  evicted sequence with `RESPONSE_EVENT_ERROR` `UNAVAILABLE` naming the oldest buffered
  sequence, and stays silent when aimed at another component; the sequence counts on across
  an instance-only restart that leaves a new epoch in the arguments (`events`); the third
  served document `EVENTS.metadata` opens, reads across two chunks, hashes to its own CRC,
  and names the bound events under their composed ids (`ftp_catalogue`);
- per-Function arming, including arming one Mode and not the other, and a Mode change emitting
  nothing;
- Activation spending one unit, a burst, a partial magazine's remainder; exhaustion,
  replenishment only, and preemption without refund;
- arming refused as inhibited, zero granting nothing, the countdown streaming only under a
  rule, and a lost change report recovered by a rule; the link-loss record raising and clearing;
- renewal cadence at half the validity period, for a Function's state and for a raised inhibit
  record; the three-period inclusive tail on both; the quiet boot; independence from rules; and
  the renewal-versus-rule collision on both report types;
- Stream rule installation, replacement, removal, default, wildcard behaviour, and every command
  result including `COMMAND_LONG_ONLY` and `UNSUPPORTED`;
- operation duplicate suppression on the correlation key, cancellation, and the refusal results;
  the probe answering the current Instance and standing unaffected by the fault gate;
- `PROFILE` resolution (issue #36): the lifecycleEffect of each row's action moving the ladder
  as its generic twin would — activate running the Activation, arm arming and getting
  `WRONG_STATE` where the generic repeat completes, deactivate taking the stop's step-9
  exception — the canonical output of a property read and its recorded replay after the
  property moved on, malformed writes refused `INVALID_INPUT` with nothing executed,
  `UNKNOWN_ACTION` for everything that does not resolve and for a `PROFILE` request to an
  unbound Function, `PROFILE_MISMATCH` for the wrong `descriptor_revision` (including 0) and
  the wrong `profile_version`, `OUTPUT_TOO_LARGE` for the bomb's over-long factory string, and
  the written value treated as Instance state across a restart; the same classification in
  the operator-control gate — profile stop and property read exempt, an arm-effect action
  reserved to `gcs_main` (`control_refused`) — a cancel of a profile run refused
  `UNSUPPORTED` with the run carrying on, a write refused `UNAVAILABLE` behind an
  outstanding run, and the read and write standing through a Fail-safe on the
  prevents-list stance;
- Instance epoch monotonicity across repeated simulated power cycles, a device restart discarding
  the rules and moving the Manager epoch, an instance-only restart keeping both, and reports
  never mixing across an epoch change;
- fault replay determinism (one scripted session, message-for-message identical between two runs
  of one seed, and a one-bit seed change landing the first fault elsewhere), both fault classes
  in one log, the Fail-safe refusing every operation, and a full fault-and-rearm cycle inside the
  scaled arm delay;
- signing in both switch positions: an unsigned round trip with the switch off, and signed
  inbound answered plus signed outbound verified through a wire round trip with it on; the
  freshness window tested at 7 s and at the 6 s edge;
- no ESAD-specific frame in the emit set of a full arm, fire and countdown cycle, and every
  logged message id one of the generic payload ids of §14 — that capture predates `STATUSTEXT`,
  which did not appear in it;
- the firearm and dropper rows behaving through the same seam with no new state machine;
- resend and recorded-status replay: the recorded stage, result and `result_time_usec` of a
  finished request, the current stage of one still running, and `UNKNOWN` + `DUPLICATE` kept for
  the two cases the record rules give it (`resend_recorded_status`);
- the probe refused `UNSUPPORTED` (`epoch_probe_refused`); a request naming epoch 0 or a
  non-matching epoch refused `STALE_INSTANCE`, executing nothing, and an accepted run ending
  `FAILED` + `STALE_INSTANCE` when the Instance goes away beneath it, never carried out on the
  replacement (`stale_instance_refused`); the Instance epoch persisting and increasing across
  restarts while the Manager epoch moves only on a real reboot (`epochs_restart`);
- the Command Results mapping: `FAILED` for a query or a non-`-1` rate naming something absent,
  `DENIED` for a non-finite, fractional, reserved or out-of-range selector, for an unused
  parameter left set and for a Response target left set, NaN still the wildcard, and a wildcard
  that matches nothing still `ACCEPTED` (`command_results`);
- one schedule per record at the shortest matching interval, with the longer rule holding the
  record back (`stream_rule_resolution`), and the budget in front of it: the over-budget install
  refused `TEMPORARILY_REJECTED` with existing rules unchanged, whole-rule suspension and
  resumption with the rate-limited `STATUSTEXT`, and a one-shot query refused when its replies
  would not fit the spare budget inside the reply window (`stream_capacity`);
- Activation durations and the `ACCEPTED` → `EXECUTING` → `COMPLETED` sequence they open up
  (`activation_duration`), a fault landing inside a run ending it `FAILED` + `FAULT`
  (`fault_ends_activation`), the cancellation bound with `CANCELLING`, `CANCEL_REFUSED` at the
  bound and a late decision still taking effect (`cancellation_bound`), the `CONTINUOUS` start
  and stop intervals with no pool report (`continuous_operation`), `INDEFINITE` never reporting
  `COMPLETED` (`indefinite_never_completes`), and a Self-activating Function acting without a
  request (`self_activating_function`);
- `change_source` and the change requester pair on `PAYLOAD_STATE`, naming the request behind a
  requested change and the Function itself behind a self-activation (`state_change_source`).

**Proven by build**: all three payload types compile for the Teensy 4.0, and the other
supported boards — the README matrix's set of Teensy 4.1, Portenta H7, Feather RP2040,
Raspberry Pi Pico, Trinket M0 and Nucleo F103RB across their transports — still compile;
`make matrix` is the sweep that proves it. The headers regenerate from the pinned
definitions by the one script.

**The rule the boot defect left behind.** The first real-hardware failure was a mav-thread
stack overflow: a `struct pm_emit` — sixteen messages, 4657 bytes measured — as a plain local
on a 2048-byte stack, with no overflow checking enabled, so the board died before USB
enumeration without a sound. The emit is static storage now and a `BUILD_ASSERT` pins the
emit-to-stack relationship, so the next size change fails the build instead of the boot.
Checks are on: `CONFIG_INIT_STACKS` fills stacks so the high water mark is readable (or turn
on `CONFIG_THREAD_ANALYZER` for it in the log), the Teensies check in hardware through
`HW_STACK_PROTECTION`/`MPU_STACK_GUARD`, and `STACK_SENTINEL` covers boards without a
hardware guard — this Zephyr no longer has a `THREAD_STACK_OVERFLOW_CHECK` option. For
maintainers: nothing may live on the mav thread's 2048 bytes without fitting its budget.

**Proven on the bench link (ticket 13)** — captured on the bomb image (faults off,
signing off, scale 1.0); evidence in `docs/evidence/generic-payload-manager/bench-capture-bomb.md`:

- the wire surface of a bomb run is exactly the intended set of §14: every one of the ten
  sent kinds appeared with the contract's field values, and no unexpected kind appeared.
  `TIMESYNC` is seen answering a `tc1=0` request and reports the device clock in ns — this
  capture predates the mainline base swap, so the reply in it carries no `target_system` or
  `target_component` (§14);
  `PAYLOAD_MEASUREMENT` is seen streaming the safe separation countdown once a rule is
  installed and is silent on a one-shot pull with no window, as §5 and §6 require.
- the deliberately-not-sent list of §14 is verified absent over the whole capture
  including the open-time backlog: no ESAD frame, no `FILE_TRANSFER_PROTOCOL`, no
  component-metadata exchange, no event message, no operator-control/control-status
  message, no typed-profile traffic.
- interoperation with a real bench host **with signing off**: a live round trip —
  enumeration, catalogue status, one-shot pulls, arm/activate/arming-refused, rule
  install and remove — all answered correctly on unsigned frames.
- the heartbeat is 1 Hz and its `custom_mode` mirror rule advances with the most advanced
  Function across the run (§2).
- the link-loss record (CDC-ACM DTR, §5) clears on each host open: every attach's backlog
  carried its `CLEAR` observation and arming succeeded, which an active record would
  refuse; its `report_sequence` climbs across successive open/close cycles, the trace of
  a raise-then-clear each time the host drops and retakes the port.

**Proven on the bench link — the firearm and dropper images** (both built from the same tip,
faults off, signing off); evidence in `docs/evidence/generic-payload-manager/bench-capture-firearm.md`
and `bench-capture-dropper.md`:

- one wildcard `PAYLOAD_INFO` request returns one record per Mode, and the firearm's two Modes
  report **one pool under one `resource_id`**, both copies carrying the same `report_sequence`,
  so a Client deduplicates as §5 requires;
- an activation of a multiple-use Mode spends its whole `burst_size` at once — five per full-auto
  activation, the pool running 30 down to 3 — and returns the Function to `ARMED`, not
  `COMPLETED`; the last burst spends the three units left rather than refusing or overshooting,
  then reports `EXHAUSTED`;
- the dropper's `activation_pattern` is `MULTIPLE` (51) on the wire, and across seven spends its
  `PAYLOAD_STATE` never left `ARMED` while `PAYLOAD_RESOURCE` alone moved, which is the dialect's
  own definition of that pattern confirmed against this device;
- activation on a spent Function is refused `WRONG_STATE` with the exhausted pool reported in the
  same window, and `DISARM` still completes after exhaustion;
- **the Safe separation window is Payload-level, so it gates arming a different Mode too.** The
  first firearm capture armed the second Mode inside the window the first Mode's activation had
  raised and was refused `INHIBITED`, the holding record reporting ACTIVE under both Functions;
  every later activation of that never-armed Mode then read `WRONG_STATE`. Waiting for the record
  to report `CLEAR` is what a Mode switch has to do. The window never blocks an already-armed
  Function, which is what let full-auto fire six times in a row.

**Proven on the bench link — the fault image** (`CONFIG_PGM_FAULT_PROFILE=3`, a self-clearing
fault first and a Fail-safe second); evidence in
`docs/evidence/generic-payload-manager/bench-capture-fault-runD.log`:

- the fault reaches the wire on all three axes at one instant and leaves them at one instant:
  `AVAILABLE`/`NOMINAL` becomes `avail=UNAVAILABLE health=DEGRADED` with
  `PAYLOAD_INHIBIT iid=3 state=ACTIVE reason=HEALTH` co-issued under both Functions, and returns
  with the record `CLEAR` after the configured hold;
- the Fail-safe reboot appears as a link drop and a return: traffic stops at 22.59 s, the host's
  read fails `Device not configured`, the port enumerates again 2.82 s later, and the reports that
  come back carry **both epochs moved forward**, `manager_epoch` 8 → 9 and `instance_epoch`
  8 → 9, while `report_sequence` restarts at 1. That is exactly how a Client tells a new Instance
  from a new report of the same one (§12);
- the fault cycle then restarts inside the new Instance, the fault record's first report there
  carrying `report_sequence` 1 again.

**Proven on the bench link — a physical power pull** (the bomb image restored, faults off, cable
pulled and re-seated mid-capture); evidence in
`docs/evidence/generic-payload-manager/bench-capture-powercycle.log`:

- the stored epoch survives the de-power rather than only the warm reset: `mepoch=1`/`ep=1` before,
  a 3.83 s gap with no device on the bus at all, then `mepoch=2`/`ep=2`. The settings partition is
  what carries it, not the processor's battery-backed register, which §12 rules out.
- a full-chip reflash is not a power cycle: programming the board erases the settings partition and
  the epochs restart at 1, so a Client that saw a high epoch must treat a reflashed bench board as a
  fresh manager rather than a regression.

**Proven on the bench link — signing raised** (`CONFIG_PGM_SIGNING_ENABLED=y`, bomb row, faults
off); evidence in `docs/evidence/generic-payload-manager/bench-capture-signing.md` and
`bench-capture-signing-runA.log`:

- every outbound dialect frame carried the signature: 54 of 54 inbound frames had
  `incompat_flags & 0x01`, and a second implementation of the same construction verified all 54
  with no bad signature;
- a signed host request is accepted and answered — enumeration, catalogue status, and an `ARM`
  answered `COMPLETED / SUCCESS` — while **an unsigned pull of the same report is dropped without
  even a `COMMAND_ACK`**, which is the dialect's rule in §5 and §14 rather than a preference;
- `SETUP_SIGNING` is accepted unsigned, so the handshake itself needs no prior key on the wire;
- the key in this capture is thirty-two zero bytes, because `bench_secret_key` (`payload_manager_firmware/src/main.c:103`)
  is left for the integrator to fill. That makes it a proof of the wire mechanism, not of key
  distribution, which §15 already keeps out of scope.

**The conformance pass, on the wire.** Every bench capture named above was taken
before this pass, so each one shows the answers the pass replaced. The pass's own
wire evidence exists now: the two post-pass runs written up in
`docs/evidence/payload-protocol-conformance/bench-capture-conformance.md` were run
against the tip images at `db12b82` and came back green — run A on the dropper
row, `bench-capture-dropper-runA.log`, 34 claims and 0 failures, and run B on
the bomb row booted twice, `bench-capture-bomb-surface-runB2.log` at 19 claims /
0 failures and `bench-capture-bomb-cancel-runB.log` at 8 / 0. (The first surface
attempt, `bench-capture-bomb-surface-runB.log`, failed 6 claims; all six were
harness bugs — a NaN packed into a query parameter the selector table fixes at
zero, and a mis-taken timing anchor — and the device was answering correctly
throughout, untouched between the failed attempt and the rerun.) On the wire
they show: a Client reads the probe as `REJECTED` + `UNSUPPORTED` naming the
epoch to adopt, and an epoch-0 request as `STALE_INSTANCE` naming the current
epoch with nothing executed; a repeat replays the recorded stage, result and
recorded time; `EXECUTING` arrives on the stages, as do the measured
`CONTINUOUS` intervals (2.002 s start, 1.502 s stop through `DEACTIVATING` to
`ARMED`, `ACTIVE` held 3 s on renewal duty alone, no `PAYLOAD_RESOURCE` in the
phase) and the `INDEFINITE` runs (two 0.801 s `SUCCESS` runs, the lifecycle
`COMPLETED` never); `CANCELLING` then `CANCELLED` inside the declared 500 ms
bound with `COMPLETED` never appearing for that key; overlapping rules giving
each record one copy per interval; `FAILED`, `DENIED` and `TEMPORARILY_REJECTED`
as what a `COMMAND_ACK` actually carries; the self-activating `proximity` acting
5.005 s after its arm with `change_source=FUNCTION`; and `TIMESYNC` naming its
requester, at 17 and 18 bytes — the message set of the bomb row is what the
prior capture recorded for it, no kind added and none missing. The last two
claims that rested on the host suites alone have since been witnessed on the
wire: the capacity pair on the short-capacity build (`suspend-runC` and
`suspend-runD`, 13 claims and no failures each — the `WARNING` riding the install's
own `COMMAND_ACK`, the Function dark 3.508 s while the other two kept their
schedule, the `INFO` riding the removal's), and an Activation ended `FAILED` +
`FAULT` on the fault-capable build (`fault-runK`, 9 claims and no failures —
`FAILED`/`FAULT` 0.501 s after the grant, `health=FAULT` on the Function's own
report, the fault record `state=FAULT reason=HEALTH`, and the Instance epoch moving
83 to 84 across the Fail-safe restart). **A green `make test` was the half of the
gate; with these five logs it is the whole of it.** What the host suites carry that
the bench cannot is not vocabulary but reach: one CDC path with one Client cannot
drive the multi-path and record-space branches of §7 and §8.

The only hardware work that sentence carried is therefore done. The two
observations still waiting — the `STATUSTEXT` notices and the fault-ended
Activation — wait on bench time, not on decisions: what remains undetermined by
*design* is what §18 lists, and that is a short list, not a backlog of
unverified behaviour.

Re-checked on the bench 2026-12-06 after the four pulls/discovery/`TIMESYNC`
fixes (4ad258e) with the Bench Client's unattended startup chain and a scripted
arm/activate run (`docs/evidence/client-sim/2026-12-06T21-10-38Z` and
`2026-12-06T21-13-34Z`): the startup announcement arrives unsolicited ahead of
the pull answers — one `PAYLOAD_CATALOGUE_STATUS` and one `PAYLOAD_INFO` per
Function — `descriptor_revision` reads 1 on the wire and the operation requests
carry that 1 and complete (`ARM` inline `COMPLETED`/`SUCCESS`, `ACTIVATE`
through `EXECUTING`), with no `PROFILE_MISMATCH`; `TIMESYNC` answers with the
§9 field order and the burst yields an offset at a ±0.5 ms bound. Each run
showed a few unread bytes and the startup run one misframed record
(id 16633708, mid-run) — classified as refusals by the Client, assertions
unaffected; the open-time backlog of #38 is the standing explanation for this
class.

The same day, a direct CDC probe drove the selector-space pulls the Client
never sends (`docs/evidence/client-sim/2026-12-06T21-25-58Z`, script included):
a `PAYLOAD_RESOURCE` pull naming foreign `resource_id` 9 answered the pool —
`ACCEPTED` with two reports, exactly the wildcard's answer — while a Stream
rule on the same id answered `FAILED` and its removal `ACCEPTED`, as the
pull-only deviation of §6 and §15 requires. `PAYLOAD_INHIBIT` pulls proved the
§6 split live: the defined, never-raised fault record answered `ACCEPTED` with
nothing sent; the raised link-loss record answered itself; an undefined id
stayed `FAILED`.

Re-checked on the bench the same day for the inhibit half of the Renewal duty
(bomb image at `4fbf59b`, faults off, a scripted arm and activate with **no
Stream rule installed**; `docs/evidence/client-sim/inhibit-renewal`): the
link-loss record opened at `report_sequence` 1 and renewed every 500 ms, half its
`valid_for_msec` 1000, and its sequence ran from 7 to 35 while no host held the
port, so the duty does not depend on a reader being there; the Safe separation
record opened on the `ACTIVATE` with its countdown link filled and renewed
`ACTIVE` at the same cadence through sequence 8. Every observation is filed under
both Functions that advertise `INHIBIT` on one shared `report_sequence`, as §5
requires, and the link-loss `CLEAR` still arrived at its own observation instant —
the renewal adds to the wire rather than standing in for the change report.

## 18. Left open

- The payload link is carried by whichever transport the build chose — UART,
  USB CDC, or Ethernet (ADR-0008) — and changing it is a reflash. Junk bytes
  are therefore expected traffic rather than an artifact (#38 tracks the
  CDC open-time backlog), every parser on the path must resync on a torn frame
  whichever transport carries it, and the link-loss Inhibit record is already
  the protocol-visible face of a plug event. What waits is mobility:
  hot-plugging and concurrent transports need the multi-client identity story
  the protocol does not yet have, and CAN stays named and unbuilt.
- Which operations each Inhibit record prevents. The gate is
  keyed to arming today because the served catalogue carries no `prevents` list to consult
  (§10, §15), and filling that list in the document settles it.
- The catalogue's runtime switch (ADR-0005; the server serves today with no switch), signing-key
  provisioning, and any ground-station rendering of a Payload Manager.

## 19. Diagram map: all forty-five, against what this device does

The upstream sequence diagrams illustrate the protocol; they are not the contract. Two things
they draw are illustration rather than requirement, and both were once logged here as
departures: they show an `ACCEPTED` stage as though it were mandated, and they show a command's
acknowledgement before the reports it acknowledged as though the order were fixed. Neither is
(§10). `<svg>/` below means
`docs/sequence-diagrams/generic_payload_sequences_svg/`, where all forty-five
files are tracked.

**Matches, with our identifiers** — the flow is what this device does; proof named:

| Diagram | What it shows | Proof here |
| --- | --- | --- |
| `<svg>/19-arming-lockout-countdown.svg` | LOCKOUT record carrying a remaining-time measurement; countdown reaches zero while the record is still `ACTIVE` | bomb run streamed the window 27.49→23.49 s under a rule and refused an `ARM` while it held; the `CLEAR`-then-`ARM`-accepted pair is firearm run B |
| `<svg>/04-overlapping-streams.svg` | overlapping rules, and the note "one schedule each": the faster rule wins while both are installed, and removing it leaves the wildcard | seam: `stream_rule_resolution` — the shorter rule's visit emits the record and the longer rule holds it back, so one observation, one `report_sequence` |
| `<svg>/05-removing-a-rule-after-its-target-is-gone.svg` | a rule installs even when its selectors match no Function; removal answers `ACCEPTED` | seam: rule installation and removal by identical entry, `-1` to remove, `0` for default |
| `<svg>/06-stream-limits.svg` | a rate the budget cannot take refused with `TEMPORARILY_REJECTED` and existing rules unchanged, then a whole rule suspended and resumed, each with its `STATUSTEXT` | seam: `stream_capacity`. `STATUSTEXT` was seen in none of the three post-pass runs either — the over-budget install was refused outright and no schedule went short of capacity — so that half of this row still rests on the seam (§17) |
| `<svg>/07-rules-reinstalled-after-a-restart.svg` | a manager restart discards the installed rules; the Client detects the restart from the moved `manager_epoch` on `PAYLOAD_CATALOGUE_STATUS` and reinstalls the rules it needs | seam: `epochs_restart` (the rule table is gone with the core and `manager_epoch` moves only on a real restart, §12) and the Client's `stream_rule_reinstall` — on an epoch move it puts every wanted rule back by identical entry, and on an instance-only restart it reinstalls nothing, because the Manager epoch says the rules survived |
| `<svg>/09-wildcard-query-too-large.svg` | a query whose replies would not fit the spare budget inside the reply window refused, sending nothing | seam: `stream_capacity`. On the bomb and firearm rows' 200 frame/s budget (6 on the dropper row) it needs a nearly full schedule to trip |
| `<svg>/11-non-safe-state-kept-current.svg` | the Renewal duty keeping a live Function current, and a suspended rule announcing itself | seam: `payload_manager_renewal` and `stream_capacity`; the renewal cadence itself was captured on the firearm image |
| `<svg>/14-indefinitely-repeatable-operation.svg` | a Function that repeats without limit and is never spent | seam: `indefinite_never_completes`, on the dropper's `grapple` |
| `<svg>/15-continuous-operation.svg` | start, `ACTIVE` while it runs, stop, and no resource traffic at all | seam: `continuous_operation`, on the dropper's `marker-light`; the measured 2 s start and 1.5 s stop were captured in run A (§17) |
| `<svg>/16-function-that-activates-without-a-request.svg` | a Self-activating Function acting on its own account, and being reported as doing so | seam: `self_activating_function`, on bomb `proximity` with its 5 s detection wait |
| `<svg>/23-restart-during-a-request.svg`, `<svg>/27-payload-replaced-during-a-request.svg` | a stale-epoch request refused, and an accepted request ending when the Instance goes away | seam: `stale_instance_refused` and `epochs_restart` — refused `STALE_INSTANCE`, and `FAILED` + `STALE_INSTANCE` for a run the old Instance had accepted |
| `<svg>/25-instance-monotonic-time-basis.svg` | the TIMESYNC estimate, the instance-monotonic basis, the probe answering with the current Instance | the echo is captured: `tc1=0` asked, `tc1=4660 ts1=1784683000000` answered; the probe answers `REJECTED` + `UNSUPPORTED` and names the current epoch (§7) |
| `<svg>/26-two-clients-with-the-same-request-id.svg` | requester identity makes two clients' identical ids distinct requests | proven at the seam (the duplicate key includes the requester); the bench used one requester, so the wire shows one |
| `<svg>/36-lost-final-status.svg` | a resend after the final status was lost returns the recorded outcome | seam: `resend_recorded_status` — the recorded stage, result and `result_time_usec`, not a fixed `UNKNOWN` + `DUPLICATE`. The diagram's own request is a `PROFILE` action, which since issue #36 this device resolves rather than blanket-refusing: a declared action runs and replays its recorded outcome, an undeclared one answers `UNKNOWN_ACTION` (§7) |

**Matches in shape, with named differences:**

| Diagram | The difference |
| --- | --- |
| `<svg>/01-discovery.svg` | `COMPONENT_METADATA` is answered (issue #35) with the general metadata file, and the catalogue is served read-only; the definition manifest digest stays zero, so the `PAYLOAD_INFO` fallback stays a documented path |
| `<svg>/13-multiple-use-operation.svg` | never reports `ARMING`, and never `RECEIVED`; `ACCEPTED` appears only on a row with a non-zero `activation_duration_usec`, and the firearm Modes and the dropper's `release` set none, so their first stage is `EXECUTING`. At exhaustion this device ends that run `COMPLETED` where the diagram keeps the Function `ARMED` — the other reading of the same clause (§10) |
| `<svg>/17-single-use-activation-interrupted.svg` | after replenishment the diagram reports `INACTIVE`, where this device lifts `COMPLETED` back to `DISARMED`, the resting state of a Function that can be armed (§10). The `FAILED` + `FAULT` pair the diagram uses is emitted here (§13) |
| `<svg>/18-request-refused-by-an-inhibition.svg` | the diagram refuses an **`ACTIVATE`** under `reason=DEVICE_INTERLOCK`; this device gates **`ARM` only** on a held record and never emits that reason, because which operations a record prevents is catalogue data and the served catalogue carries no `prevents` list (§10). The refusal shape itself is exactly what the firearm run captured |
| `<svg>/10-monitoring.svg` | the diagram keeps `availability=AVAILABLE` with `health=DEGRADED` and streams a 500 ms measurement; this device reports `avail=UNAVAILABLE` throughout a fault |
| `<svg>/39-cancel-not-decided-in-time.svg` | the refusal at the declared bound needs the row's `cancel_decision_usec` to run past `cancel_response_usec`, and no shipped row sets it, so the device answers as the cancel is processed and `CANCELLING` arrives at receipt. The bound and the late decision are proven at the seam (`cancellation_bound`) |
| `<svg>/40-cancelling-a-non-cancellable-action.svg` | the answer matches — a cancel naming a Function that declares no bound returns that run's current stage with `UNSUPPORTED` (§7) — but only bomb `command-detonate` declares a bound at all, so every other Function on every row takes this branch |
| `<svg>/31-shared-resource-exhausted.svg` | **not the payload pool** — it is `STORAGE_INFORMATION` and a profile action, neither of which this device emits, so the storage scene belongs to typed profile operations. The carrier for a shared Unit pool is `PAYLOAD_RESOURCE` (§14), and for pool exhaustion the diagram to read is 13 |

**Not implemented here** — a client must not wait for any of these: `<svg>/02-…` and
`<svg>/03-…` (router and gateway: this is one manager, no trust list); `<svg>/08-…` (the client
finds the gap in a wildcard answer by comparing against the catalogue inventory — the inventory
is served now (issue #35), this gap-finding exchange is not); `<svg>/12-payload-event.svg` (events absent); `<svg>/20-…`, `<svg>/21-…`,
`<svg>/38-…`, `<svg>/41-…` and `<svg>/42-…` (multi-Client pre-emption and the cancellation
nuances past the bound: an accepted `ARM` and an accepted `RUN_SELF_TEST` both complete at once,
so neither is ever outstanding to be disarmed or cancelled, and one Client on the bench link has
no peer to pre-empt); `<svg>/22-request-from-a-station-not-in-control.svg` (the manager applies the
step-5 `NOT_IN_CONTROL` refusal once it has read a system-manager `CONTROL_STATUS`, proven at the
seam (`control_refused`), but the bench sends none and the `MAV_CMD_REQUEST_OPERATOR_CONTROL`
handshake the diagram's client performs is not implemented); `<svg>/24-stop-without-a-return-path.svg`; `<svg>/28-…`, `<svg>/29-…`,
`<svg>/30-…`, `<svg>/32-…`–`<svg>/35-…`, `<svg>/37-…`, `<svg>/43-…` (typed profile actions,
properties, bound services, relays — off the connector); `<svg>/44-…` (needs
`EXTENDED_SYS_STATE`); `<svg>/45-disarming-a-store-armed-through-esad.svg` (ESAD is below the
connector).

Every wire-visible claim in this map carries the caveat of §17: the pre-pass captures prove the
device that ran, and the post-pass runs prove this one.
