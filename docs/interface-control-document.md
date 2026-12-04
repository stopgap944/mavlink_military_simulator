# Interface Control Document — the simulated Payload

This is the contract for the Teensy 4.0 bench device that simulates a Payload speaking the
MAVLink-M generic payload protocol over the bench link. It is what a drone-side effort is
built from. It states what the device sends, what it accepts, what it deliberately does not
send, and the readings of the dialect that this device chose. Where a later change would
break a Client, that is noted.

Names follow `GLOSSARY.md`: Payload Manager, Payload, Function, Mode, Client, Activation,
Replenishment, Instance, Inhibit record, Stream rule, Renewal duty, Manager epoch, Bench
link, Safe separation timer, Fail-safe, Private function, Display label.

Source of truth for behaviour is the payload manager core
(`lib/payload_manager/payload_manager.h`, `lib/payload_manager/payload_manager.c`).
This document records what its fourteen implementation tickets
decided; the tickets are under `.scratch/generic-payload-manager/`.

**If you are writing the Client rather than the firmware**, read
`docs/client-interface-guide.md` first: same contract, ordered by what a client does, with the
flows checked against captured hardware and mapped against the upstream sequence diagrams. This
document stays the authority when the two disagree.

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
Display label and validity period, plus the Payload's resource pool capacity and burst size,
its safe separation duration and its fault row.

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
| Functions | 2 | 2 | 1 |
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

The base mask 511 is `RESOURCE(1) | INHIBIT(2) | MEASUREMENT(4) | ARM(8) | ACTIVATE(16) |
RESET(32) | SELF_TEST(64) | DISARM(128) | DEACTIVATE(256)`. Bomb proximity reports 1023. No
Function advertises `PROTECTIVE` (see ADR-0007), and the bomb's proximity is the only
**Self-activating** Function.

Every Function advertises `DEACTIVATE` because the dialect requires it of a Function that can
report `ACTIVE`, or whose discrete Activations can be stopped while they run, whatever starts
them: a Client can then always make it safe or stop it from `PAYLOAD_INFO` alone.

A burst size of 0 in the configuration reads as 1, so a Function that never heard of the
field spends one unit.

## 4. Private Function types

Both bomb Functions report `PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED` (65534). Every Private
function arrives with that same codeword, and the dialect says the catalogue entry names the
private definition with a reverse-domain `privateTypeKey` — which is exactly the catalogue
this device does not serve (ADR-0005). The keys therefore live here:

| Payload | Function | Reverse-domain key |
| --- | --- | --- |
| Bomb | command-detonate | `com.teensy-mavlink.command-detonate` |
| Bomb | proximity | `com.teensy-mavlink.proximity` |

The key is not on the wire: nothing carries it, because the catalogue that would carry it is
absent. It is the value a Client matches to know what the codeword means, and a Client that
does not recognise it treats the Function type as unknown even if it knows another private
definition. The firearm and dropper use standard types and need no key.

*No organisation domain for these keys is recorded anywhere else in this repository; this
document is where they are fixed.*

## 5. Inhibit records and the countdown measurement

The catalogue would define these identifiers too, so this document names them.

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
is absent from pulls and from rules — the device says nothing about it.

**What link loss means on this board.** The MAVLink UART on both Teensies is the USB CDC-ACM
virtual port, and a CDC-ACM device-side port cannot see the cable — what it can see is the
host data-terminal signal. The board reads DTR with `uart_line_ctrl_get` on each 100 ms poll
and reports it through `payload_manager_report_link`: set while the host holds the virtual
port open, clear when the host closes the port and on USB reset and disconnect. That is the
honest form of the condition — without a host holding the port no byte flows in either
direction — with two consequences a Client must expect: after a device boot the link-loss
record is raised until the host opens the port, and a peer that opens the port without
asserting DTR reads down, with arming inhibited until it does. The Nucleo's real UART has no
such line state: an unsupported read is skipped rather than reported, so its link-loss record
is never raised.

**Currency is by change and by rule, both.** Opening and closing a record emits a report of
its own, as any state change does. An installed `PAYLOAD_INHIBIT` rule then keeps a raised
record current at the Client's chosen interval, each scheduled copy a fresh observation; that
is how a lost change report is recovered. The Renewal duty covers a live Function's
`PAYLOAD_STATE` only and does not keep records current.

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

Answers, on `COMMAND_ACK`:

- `ACCEPTED` — a rule command naming a report this manager can stream, including a wildcard
  that matches nothing and a selector naming a Payload this manager does not present, and a
  one-shot pull that produced no record because the selectors matched nothing.
- `UNSUPPORTED` — a message id outside the streamable payload reports, and a command this
  manager does not know on either carrier.
- `COMMAND_LONG_ONLY` — a command this manager knows arriving on `COMMAND_INT`. It changes
  nothing, so the retry is the Client's.
- `FAILED` and `TEMPORARILY_REJECTED` are never computed here.

A `PAYLOAD_INFO`, `PAYLOAD_STATE`, `PAYLOAD_RESOURCE`, `PAYLOAD_INHIBIT` or
`PAYLOAD_MEASUREMENT` pull returns exactly one fresh copy per matching record. A selector that
names no Function this Payload has returns nothing rather than a fabricated record.

The rule table:

- Key: (message id, `payload_id` selector, `function_id` selector, record selector). Two
  different tuples are two rules; the same tuple replaces what it found rather than
  accumulating a second stream.
- Interval `0` resolves at emit time against the Payload type's own default for that report
  (`pm_config.default_interval_usec`). Those defaults are all zero today, so restoring the
  default silences; giving a Payload type a default stream is a data change.
- Interval `-1` removes the identical entry and answers `ACCEPTED`, even when that entry is
  already absent or its target has gone.
- A wildcard installs a rule across every matching Function and record. Where several
  different rules match one record, each keeps its own schedule, so overlapping wildcards can
  each emit a copy of the same record. The dialect would give that record one schedule at the
  shortest interval; this device does not collapse them (see §10).
- The table is fixed at eight entries. An install that overflows it makes the first entry way
  and still answers `ACCEPTED`, because no capacity is budgeted here (see §10).
- The table is walked on every tick, so a rule change takes effect without a restart. The
  first scheduled report comes one interval after the install, and every scheduled report is a
  fresh observation with its own `report_sequence` and observation time.
- A streamed `PAYLOAD_CATALOGUE_STATUS` carries no request key and is broadcast: requester and
  target 0.

Only the long command carrier is accepted. Commands the manager knows are `REQUEST_MESSAGE`
and `SET_MESSAGE_INTERVAL`.

## 7. Operations

Accepted generic operations: `NONE` (the probe, which asks for no operation and answers the
current Instance), `ARM`, `DISARM`, `ACTIVATE`, `DEACTIVATE`, `RESET`, `RUN_SELF_TEST`.
Anything else is answered unsupported, and a generic operation the addressed Function does not
advertise is answered unsupported too.

**The probe stands outside the gates.** There is no operation for it to need a capability, and
it reads without changing, so neither the fault gate nor the inhibit gate refuses it: a probe
answers `COMPLETED` + `SUCCESS` even under a Fail-safe, and its status' epoch fields carry the
current Instance. Duplicate suppression on the request key applies to it like everything else.

An operation request is answered with `PAYLOAD_OPERATION_STATUS`, never with a
`COMMAND_ACK`. Both directions of the exchange are correlated on the keys the protocol
defines. `PAYLOAD_OPERATION_CANCEL` is accepted and answered.

- A repeated request carrying the same requester (system, component), session id and request
  id is answered as a duplicate and does not re-run the operation.
- An arm that is already satisfied, arriving under a fresh request key, is accepted rather
  than reported as a duplicate.
- `ACTIVATE` requires the addressed Function to be armed; otherwise it is refused with a
  wrong-state result.
- Gate order: capability check, then the fault gate (every generic operation but
  the probe), then the inhibit gate (`ARM` only), then the Activation precondition.
  So a fault reads `INHIBITED` rather than `WRONG_STATE`, and an unarmed Activation
  reads `WRONG_STATE`.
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

Changing which Mode the operator input drives is a local act on the device: it changes no
Function's arming and emits nothing at all, which is why a Mode change can never arm or
disarm anything.

## 8. Activation, the resource pool and Replenishment

A resource is one pool scoped to the Payload and its Instance, identified by `resource_id` —
not a per-Function quantity. Spending through one Mode empties what the other Mode has to
draw on. The pool report is emitted under every Function that advertises `RESOURCE`, so a
Function-scoped query always answers, and the Client deduplicates on the resource id.

- An accepted `ACTIVATE` spends its units at request time (status `EXECUTING`, result
  `UNKNOWN`, state `ACTIVATING`, a fresh pool report) and ends on the first tick strictly later
  than the request: `COMPLETED` if the pool holds nothing, otherwise back to `ARMED` for the
  next discrete Activation.
- A full-auto Mode spends its configured burst from the one shared pool in a single
  Activation. Against a partly-filled magazine it spends what is left rather than refusing or
  overspending, so the count lands at zero and the run completes the magazine.
- Exhaustion is reported as the exhausted state with a zero remaining count.
- Only a changed replenishment epoch replenishes a spent unit — never a reset and never a
  state change. The board's observation of the loaded store arrives as configuration
  (`pm_config.resource_replenishment_epoch`, beginning at 1; 0 means unknown); the core
  compares it at every tick and inbound message, refills on a change, and lifts `COMPLETED`
  Functions to `DISARMED`. Completion yields only to Replenishment. The refill itself emits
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
where the answer echoes the request's `ts1` into its own `tc1` and carries the device
clock, converted to nanoseconds, in its own `ts1`. A `TIMESYNC` with `tc1` already filled
is the Client's echo and is not answered.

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
| Overlapping wildcard rules each keep their own schedule, so the shortest interval does not win. | The dialect gives a record one schedule at the shortest interval. Collapsing rules here would need the rule table to resolve matches per record; the spec put capacity budgeting out of scope. Each rule's own rhythm is what a Client installed. |
| A fixed rule table that is full evicts the first entry and still answers `ACCEPTED`. | Capacity budgeting, rule suspension and the associated status text are out of scope, so the manager does not compute whether a schedule would overflow. `ACCEPTED` means "installed", not "budgeted". |
| A burst against a partially-filled magazine spends what is left. | One control action, one count change, and the magazine lands at zero rather than refusing a request the hardware could partly satisfy. |
| A `PAYLOAD_STATE` rule due on the same tick as a Renewal takes the renewal's copy as its scheduled observation: one report on the wire, and the rule's schedule advances. | The safety duty must not be skipped for a Client's schedule, and the report is a fresh observation either way. The renewal wins the slot. |
| At the end instant of the Safe separation window the countdown reads exactly `0.0` beside an `ACTIVE` record with the arm still refused: zero grants nothing. | The window closes on the first tick strictly later than its end, and the refusal gate reads the record's state, not the raw clock, so a stale or lost report cannot falsely signal readiness. |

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
- A renewal carries the same content as a change-driven report, never a reduced form.
- Renewals come from the safety reserve and are independent of any Stream rule the Client
  installed.
- Unsolicited intervals default to zero, so startup, change and renewal are the only
  unsolicited traffic. A per-type default field is retained in the configuration table, so
  giving a Payload type a default stream stays a data change.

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
  move. Operation records are forgotten, Functions boot `DISARMED` and report sequences restart;
  the instance-only restart emits nothing itself, so startup reports arrive with the Renewal
  duty.
- **Only the Teensy 4.0 has the storage carve.** `boards/teensy40.overlay` splits the 2 MB
  external quad-SPI NOR (W25Q16, 4 KB erase blocks) — the chip the firmware executes from —
  into `application` (`0x0`–`0x1c0000`) and `settings` (`0x1c0000`, 256 KB), the latter chosen
  as `zephyr,settings-partition`, with ZMS as the settings backend over the flash map. The
  persisted value is `pm/instance_epoch`, a `uint64_t`. The battery-backed register on the
  processor survives a warm reset but not a power cycle, so it is a cache and not the answer.
  Teensy 4.1 and the Nucleo have nothing carved and no settings backend as configured: they pass
  no persist hook, so their epoch lives in memory and is lost on a power cycle.
- Two restart modes exist. The default is a real device reboot (`sys_reboot`), which drops the
  USB bench link and forces the host to re-enumerate — the failure mode an integrator meets
  first. `CONFIG_PGM_RESTART_INSTANCE_ONLY` restarts the device-side Instance only, keeping the
  log and the installed rules so scripted runs stay cheap. A Fail-safe asks for the restart and
  the board's poll performs it after transmitting, so the record and state reports that say so
  reach the log before the link drops.
- Settings storage is a board-layer concern: the core receives the persisted epoch as
  configuration and asks the board to keep it through a hook. The core never reads or writes
  storage, and the board only ever saves from its MAV thread, never from an ISR.
- An operation request carrying a stale epoch is answered with the request's epoch echoed
  against `current_instance_epoch`, but is not refused. Whether to answer `STALE_INSTANCE` is
  left open.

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

`HEARTBEAT`, `TIMESYNC`, `COMMAND_ACK`, `PAYLOAD_INFO`, `PAYLOAD_STATE`, `PAYLOAD_RESOURCE`,
`PAYLOAD_INHIBIT`, `PAYLOAD_MEASUREMENT`, `PAYLOAD_CATALOGUE_STATUS`,
`PAYLOAD_OPERATION_STATUS`.

Nothing else. The board transmits the core's emit set and nothing of its own — one transmit
path, no pack or decode call of its own — so no frame of any kind reaches the connector without
passing through the payload manager seam.

### Accepted inbound

`COMMAND_LONG` (`REQUEST_MESSAGE`, `SET_MESSAGE_INTERVAL`), `COMMAND_INT` (answered
`COMMAND_LONG_ONLY`, changed nothing), `TIMESYNC`, `PAYLOAD_OPERATION_REQUEST`,
`PAYLOAD_OPERATION_CANCEL`, and `SETUP_SIGNING` — the only unsigned frame accepted while
signing is on. Anything else is ignored, including an `ESAD_ARMING` that a legacy Client puts
on the connector.

### Deliberately not sent

| Not sent | Why |
| --- | --- |
| `ESAD_STATE`, `ESAD_ARMING`, `ESAD_CONFIG`, and any ESAD-specific frame | The ESAD track lives below the connector (ADR-0002). |
| A status frame of the device's own alongside the generic ones | The generic reports are the state of record; a second one would need deduplicating. |
| The payload catalogue document, the component metadata exchange, and file transfer | Deliberately absent (ADR-0005). `PAYLOAD_CATALOGUE_STATUS` is answered with counts, state `UNAVAILABLE`, and the definition manifest digest unfilled (all zero). Session and request ids stay 0: no catalogue session exists. |
| Events, current event sequence, event bindings | Now expressible in the generated dialect and deliberately unimplemented; nothing is emitted (see the note below the table). |
| Operator control arbitration, the control status message, the gateway trust list | Out of scope; inbound ones are ignored and nothing is emitted. |
| Typed profile traffic — capability profiles, profile actions, properties | Out of scope. A profile operation arriving without a catalogue is answered with the defined unsupported or mismatch result. |
| `PAYLOAD_OPERATION_*` on a schedule | Operation status answers a request; it is never streamed and no rule can be installed for it. |

**Now expressible, deliberately unimplemented.** The mainline standard half brings seven messages
into the generated dialect that the curated standard copy could not express: the Events family
`EVENT` (410), `CURRENT_EVENT_SEQUENCE` (411), `REQUEST_EVENT` (412) and `RESPONSE_EVENT_ERROR`
(413), and the Component-Information messages `COMPONENT_INFORMATION` (395),
`COMPONENT_INFORMATION_BASIC` (396) and `COMPONENT_METADATA` (397). This device implements none of
them and emits none, so their absence is a choice and not a gap to rediscover. Implementing Events
means sequence tracking and the request-for-missed-events exchange, and that is follow-on work. The
payload catalogue document and the component metadata exchange that would put `COMPONENT_METADATA`
and `COMPONENT_INFORMATION` to use stay deliberately absent (ADR-0005).

**What taking the standard half from mainline did to the wire surface.** It left the set of this
section exactly as listed — no message kind added and none removed — and changed one message's
shape rather than the surface. Mainline `TIMESYNC` carries the `target_system` and `target_component`
pair of §9, which the standard copy this device built against before the swap did not, so `TIMESYNC`
is no longer the two-field frame it was. A Client that parsed `TIMESYNC` positionally has to be
told, and must decode it through the generated headers as §9 says.

## 15. Deliberate deviations from the dialect

Each of these is a deviation, with its reason. Do not repair one without reading the reason.

| Deviation | Reason |
| --- | --- |
| No ESAD-specific message is put on the bench link at all, and none is relocated to a debug link. | The drone speaks one uniform protocol to any payload, while the arming hardware below the Payload's own boundary keeps a comms spec its manufacturers will not replace. A capture of the connector is therefore a true record of what a drone would see. This board has one UART and routes nothing to a debug link, so the ESAD detail is absent rather than relocated. |
| The `ESAD_LOCAL_REQUEST_EXECUTE` (2) arming request value is dropped, not translated. | It was never part of the upstream `MAVLINK_M_ESAD_ARMING_REQUEST` enum, which defines only DISARM and ARM. It was this project's invented third value for "fire, as distinct from arm", and the generic model already says it: `PAYLOAD_OPERATION_ACTIVATE`. |
| Signing is off by default, though the dialect mandates signing for the link. | The dialect explicitly names a bench or simulation as a setup without authentication. Key distribution is out of scope: there is no well-known bench key and no standard assignment mechanism, so requiring signing today would need a secret no mechanism can deliver. |
| The payload catalogue, its component metadata exchange and its file transfer service are absent. | Out of scope for the branch. Catalogue status is reported `UNAVAILABLE` with the manifest digest unfilled, and the Client follows the documented fallback of using `PAYLOAD_INFO`. Keeping the catalogue off the discovery path makes adding file transfer later additive rather than a rewrite. |
| The bomb's Functions are typed `VENDOR_DEFINED` rather than the standard `ELECTRONIC_SAFE_AND_ARM`. | The generic protocol's own text pins the safe-and-arm function type to single-use activation and ties its disarm path to the ESAD messages, which no longer ride the connector. The private keys in §4 carry the meaning instead. |
| The bomb does not advertise `PROTECTIVE`. | The flag means the armed state protects the vehicle, and its practical effect would cancel the stop semantics chosen for a disarm. The on-the-ground caution wanted from it is already carried by the `SELF_ACTIVATING` flag's own text (ADR-0007). |
| Overlapping wildcard rules each keep their own schedule rather than the record taking one schedule at the shortest interval. | Capacity budgeting, rule suspension and the associated status text are out of scope, so no match resolution per record is computed. |
| A full rule table evicts the first entry and still answers `ACCEPTED`; `FAILED` and `TEMPORARILY_REJECTED` are never computed. | The manager answers `ACCEPTED` rather than computing whether a schedule would overflow. |
| Only the long command carrier is accepted; the integer carrier is answered `COMMAND_LONG_ONLY`. | So a Client can retry once and move on rather than being ignored. |
| Inhibit and measurement capabilities are advertised on every Function of every type. | The operator's countdown needs the record plus its linked remaining-time measurement. This reverses an earlier decision to leave both capabilities off, and it is the reason those capabilities appear at all in this branch. |
| `PAYLOAD_OPERATION_STATUS` is the only answer to an operation request; a `COMMAND_ACK` is never sent for one. | The protocol's own correlation rules: operation status carries the Instance, the stage, the result and the preemption fields a `COMMAND_ACK` cannot. |
| A `PAYLOAD_RESOURCE` pull ignores the record selector of §6: a `resource_id` the Payload does not have still answers its pool. The inhibit and measurement pulls honour it. | Every row here owns one pool with one `resource_id`, so the selector cannot distinguish anything today, and honouring it would only answer nothing where the pool is the true answer. Fix it when a Payload carries more than one pool, not before. Recorded from the hardware capture rather than found in review. |
| `ARMING`, `ACTIVE` and `DEACTIVATING` are never reported. What the device reports is `DISARMED`, `ARMED`, `ACTIVATING` (for one tick) and `COMPLETED`. | These are simulated device types: arming and firing are instantaneous, so the Activation run completes on the first tick strictly later than the request and the intermediate states have no duration to be seen in. They are reserved for hardware with real travel time — which needs the activation-duration field of §18 — not oversights. The renewal duty already treats all five live states as live, and the heartbeat mirror rule (§2) ranks the full ladder, so a type that does report them needs no rule change. Deliberate; confirm with the owner before any "fix" adds a fake duration. |
| The operation stages are a subset: `EXECUTING`, `COMPLETED`, `REJECTED` and `CANCELLED` are emitted, while `RECEIVED`, `ACCEPTED`, `FAILED` and `CANCELLING` never are. | Same cause as the row above — nothing here runs long enough to be received, accepted and cancelled in turn, so a request is answered on the tick it is taken. Written down because every upstream sequence diagram shows an `ACCEPTED` stage, so its absence reads as a gap rather than a choice: a Client must not wait for `ACCEPTED`, since the first stage of a successful activation is `EXECUTING`, whose `result` is `UNKNOWN` because the result carries nothing until the stage says so. Distinct from a `COMMAND_ACK` `result=ACCEPTED`, which means a command was accepted. |

## 16. Payload type selection

The Payload type is chosen at **compile time**, by the Kconfig choice `PGM_PAYLOAD_BOMB` /
`PGM_PAYLOAD_FIREARM` / `PGM_PAYLOAD_DROPPER`. One firmware image simulates any of the three
and nothing else changes: the row is the single source of the identity, Functions, patterns,
capability flags, capacity, burst size, labels, arm delay, default intervals and fault profile.

**The board builds the bomb by default** (`PGM_PAYLOAD_BOMB`), so a build that says nothing
presents the same Payload it always did. The payload type is not runtime-changeable; a fourth
type is a data change plus a choice entry, not new logic.

## 17. Verification status

What has been proven, and how. The board layer is not unit tested: its acceptance is a capture
of the bench link showing the expected message set.

**Proven at the seam** — the payload manager core, host-compiled with an injected clock, run by
`make test` (ten test binaries):

- enumeration of Functions by wildcard and specific selectors, with `PAYLOAD_INFO` content and
  the "selector matches nothing" case; catalogue status with counts, state and unfilled digest;
- per-Function arming, including arming one Mode and not the other, and a Mode change emitting
  nothing;
- Activation spending one unit, a burst, a partial magazine's remainder; exhaustion,
  replenishment only, and preemption without refund;
- arming refused as inhibited, zero granting nothing, the countdown streaming only under a
  rule, and a lost change report recovered by a rule; the link-loss record raising and clearing;
- renewal cadence at half the validity period, the three-period inclusive tail, the quiet boot,
  independence from rules, and the renewal-versus-rule collision;
- Stream rule installation, replacement, removal, default, wildcard behaviour, and every command
  result including `COMMAND_LONG_ONLY` and `UNSUPPORTED`;
- operation duplicate suppression on the correlation key, cancellation, and the refusal results;
  the probe answering the current Instance and standing unaffected by the fault gate;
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
  logged message id one of the ten generic ids above;
- the firearm and dropper rows behaving through the same seam with no new state machine.

**Proven by build**: all three payload types compile for the Teensy 4.0, and the other supported
boards (Teensy 4.1, Nucleo-F103RB) still compile; the headers regenerate from the pinned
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
signing off, scale 1.0); evidence in `.scratch/generic-payload-manager/bench-capture-bomb.md`:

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
faults off, signing off); evidence in `.scratch/generic-payload-manager/bench-capture-firearm.md`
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
`.scratch/generic-payload-manager/bench-capture-fault-runD.log`:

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
`.scratch/generic-payload-manager/bench-capture-powercycle.log`:

- the stored epoch survives the de-power rather than only the warm reset: `mepoch=1`/`ep=1` before,
  a 3.83 s gap with no device on the bus at all, then `mepoch=2`/`ep=2`. The settings partition is
  what carries it, not the processor's battery-backed register, which §12 rules out.
- a full-chip reflash is not a power cycle: programming the board erases the settings partition and
  the epochs restart at 1, so a Client that saw a high epoch must treat a reflashed bench board as a
  fresh manager rather than a regression.

**Proven on the bench link — signing raised** (`CONFIG_PGM_SIGNING_ENABLED=y`, bomb row, faults
off); evidence in `.scratch/generic-payload-manager/bench-capture-signing.md` and
`bench-capture-signing-runA.log`:

- every outbound dialect frame carried the signature: 54 of 54 inbound frames had
  `incompat_flags & 0x01`, and a second implementation of the same construction verified all 54
  with no bad signature;
- a signed host request is accepted and answered — enumeration, catalogue status, and an `ARM`
  answered `COMPLETED / SUCCESS` — while **an unsigned pull of the same report is dropped without
  even a `COMMAND_ACK`**, which is the dialect's rule in §5 and §14 rather than a preference;
- `SETUP_SIGNING` is accepted unsigned, so the handshake itself needs no prior key on the wire;
- the key in this capture is thirty-two zero bytes, because `bench_secret_key` (`src/main.c:103`)
  is left for the integrator to fill. That makes it a proof of the wire mechanism, not of key
  distribution, which §15 already keeps out of scope.

**Nothing else is pending on hardware.** What remains open in this contract is what §18 lists as
unbounded by design, not what is unverified.

## 18. Left open

- Whether a stale-epoch operation request should be refused with `STALE_INSTANCE`. Today it is
  echoed and answered, not refused.
- An activation run that must outlast one board tick needs an activation-duration field. Today a
  run always ends on the first tick strictly later than the request.
- The catalogue's runtime switch (ADR-0005), key provisioning, and any ground-station rendering
  of a Payload Manager.
