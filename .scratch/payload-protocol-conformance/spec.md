# Payload protocol conformance: make the simulator say what the spec says

Status: ready-for-agent

## Problem Statement

The simulator was built and verified against the forty-five sequence diagrams, and it passes every
one of those checks. But the normative prose of the protocol — `deps/mavlink-military/docs/en/services/generic_payload.md`,
vendored in this repo at the very commit the dialect is pinned to, and never read during the first
fourteen tickets — says things the diagrams do not. Reading it turns up eight places where a Client
written to the spec sees something other than what the spec promises it:

1. **A Client that loses an Activation's final status and resends gets nothing back.** The spec says a
   repeat under a recorded key returns "the recorded stage, result, and output: the current stage of a
   request that is not yet final, the final stage and result of one that is, or REJECTED with its
   reason". We answer `UNKNOWN` plus `DUPLICATE` with empty output, every time. That is the answer the
   spec reserves for "any other field differs, or the key is still recognised but its outcome is no
   longer held" — so the one case the resend mechanism exists for is the one case we get wrong: the
   Client that missed `COMPLETED` cannot find out whether the Unit was spent.
2. **The epoch probe is answered the wrong way.** The spec has a Client send `operation = NONE` to learn
   the current Instance, and step 6 of the Processing Order answers it "UNSUPPORTED for operation NONE
   or an unrecognised operation" — a refusal. We answer `COMPLETED` plus `SUCCESS`. It has been invisible
   because the Client reads the epoch from `current_instance_epoch` either way.
3. **A stale Instance is accepted instead of refused.** Step 8 requires `REJECTED` plus `STALE_INSTANCE`
   "when `instance_epoch` is 0 or does not match the current instance", and *Instance Changes* requires a
   request the old Instance had already accepted to end `FAILED` plus `STALE_INSTANCE`. We answer
   stale-epoch requests and have never emitted `STALE_INSTANCE` at all. Note that epoch 0 counts as
   stale — which our own Client has been sending.
4. **Overlapping Stream rules double-report.** "Where several rules match one record, the shortest
   interval wins, and the record has one schedule." We keep one schedule per rule, so a wildcard rule
   plus a single-Function rule emit two copies of the same record, each with its own `report_sequence`.
5. **A full rule table silently evicts.** The spec computes the worst-case load before accepting a
   positive interval and, over budget, "answers `MAV_RESULT_TEMPORARILY_REJECTED` and leaves existing
   rules unchanged". We evict the oldest entry, install the new rule and answer `ACCEPTED` — so a Client
   loses a Stream rule it installed and never installed it and cannot tell which.
6. **Three `COMMAND_ACK` results are beyond us.** The manager can only ever send `ACCEPTED`,
   `UNSUPPORTED` and `COMMAND_LONG_ONLY`. The Command Results table also requires `FAILED` (a query, or a
   rate other than `-1`, naming a Payload, Function or record that does not exist) and `DENIED` (a
   selector or interval that is non-finite, fractional, reserved or out of range, or an unused parameter
   that is not zero). Today a query for a never-raised Inhibit record is answered `ACCEPTED` and silence
   where the table says `FAILED`.
7. **`STATUSTEXT` is never sent**, and the spec requires it, rate-limited, "when a rule is suspended or
   resumed".
8. **`PAYLOAD_STATE` never says what changed the lifecycle.** "The message carries `change_source` and the
   requester of the most recent lifecycle change." We do not set `change_source` anywhere.

Separately, an Activation completes on the next scheduler tick. There is therefore no interval between
being granted and being finished for `ACCEPTED`, `EXECUTING`, `FAILED`, `CANCELLING` or a pre-emption to
occupy — which is the shared root cause of several of the above and of a stack of behaviours the docs
describe that this device simply cannot demonstrate.

And the base itself is wrong in a way nobody chose: the standard half of the dialect is sourced from
whatever pymavlink happens to be installed, not from mainline MAVLink and not pinned at all. ArduPilot's
curated copy holds 207 messages with nothing at all between id 400 and 9000, so the Events family and
the Component-Information messages that the MAVLink-M documentation cites freely are not in what we
build, even though MAVLink-M's own published common-set reference lists them. Two documented concepts
are therefore inexpressible in our build for a reason that has nothing to do with either project.

## Solution

Fix all eight at the core, then give Activations a real, configurable duration so the intermediate
stages exist in time rather than all firing at once, then light up the dialect features the docs use
and we currently advertise without exercising — `INDEFINITE`, `CONTINUOUS`, a genuinely self-activating
Function, a shared-pool storage reading — and let cancellation have time to mean something. Then pin
both halves of the dialect explicitly and take the standard half from mainline MAVLink, so the base is
reproducible and Events and Component Metadata become things we *choose* not to implement rather than
things we cannot express.

Nothing here changes what the three simulated Payloads are: the bomb, the firearm and the dropper keep
their Functions, their Modes and their Unit pools. This is about how faithfully the exchange is spoken.

A distinction worth carrying through the whole pass: several behaviours previously called deviations
turn out to be permitted latitude, and are taken up for diagram fidelity, not for compliance — emitting
`ACCEPTED`, the coarser lifecycle ladder, ending the last Unit of a `MULTIPLE` Function at `COMPLETED`
rather than holding `ARMED`, lifting a Replenished Function to `DISARMED` rather than `INACTIVE`, and
answering the catalogue `UNAVAILABLE` with an all-zero manifest digest. One previously-called deviation
is not a deviation at all: the spec says the command-level `COMMAND_ACK` "does not acknowledge or
delimit reports", so sending a report before its acknowledgement is legal and the diagram's opposite
ordering is equally legal.

## User Stories

1. As a drone integrator, I want a resend of a request whose final status I lost to return the recorded status, so that I can find out whether the Activation happened instead of guessing.
2. As a drone integrator, I want that recorded status to carry the `result_time_usec` the manager originally produced, so that I can age the answer honestly rather than treating it as freshly observed.
3. As a drone integrator, I want `UNKNOWN` plus `DUPLICATE` reserved for a repeat that genuinely differs or whose outcome has been forgotten, so that the two situations stay distinguishable on the wire.
4. As a drone integrator, I want the epoch probe refused with `UNSUPPORTED` rather than completed, so that a Client built from the docs recognises the answer as the refusal the Processing Order promises.
5. As a drone integrator, I want a request naming a stale Instance refused with `STALE_INSTANCE`, so that I learn immediately that I am talking to a Payload that is no longer there.
6. As a drone integrator, I want that refusal to name the `current_instance_epoch`, so that I can adopt the new Instance without a second round trip.
7. As a drone integrator, I want an operation the old Instance had already accepted to end `FAILED` with `STALE_INSTANCE`, so that a Payload swapped out mid-Activation does not leave me waiting on a status that never comes.
8. As a drone integrator, I want a request carrying Instance epoch 0 to be treated as stale, so that I am forced to name an Instance rather than silently addressing whichever one is current.
9. As a Client developer, I want an `Instance`-epoch-0 request from my own side to be refused loudly, so that I do not spend a flight believing my requests were addressed to an Instance I never read.
10. As a drone integrator, I want overlapping Stream rules to resolve to one schedule per record at the shortest matching interval, so that installing a wildcard plus a narrow rule does not double my report rate.
11. As a drone integrator, I want each scheduled report to be a fresh observation with its own `report_sequence`, so that de-duplication by sequence still works under overlapping rules.
12. As a drone integrator, I want an over-budget interval refused with `TEMPORARILY_REJECTED` and my existing rules untouched, so that a rejected request leaves the state I can reason about instead of quietly costing me a Stream rule.
13. As a drone integrator, I want a `STATUSTEXT` when a rule is suspended or resumed, so that I can see capacity pressure rather than infer it from missing reports.
14. As a drone integrator, I want that `STATUSTEXT` rate-limited, so that a flapping rule cannot flood the link that is already short of capacity.
15. As a drone integrator, I want a query for a record that does not exist answered `FAILED`, so that I can tell "no such record" apart from "record exists, nothing to say".
16. As a drone integrator, I want a wildcard that matches nothing still answered `ACCEPTED`, so that the legitimate empty answer stays distinguishable from a mistake.
17. As a drone integrator, I want a fractional, non-finite, reserved or out-of-range selector answered `DENIED`, so that a bad parameter is a rejection rather than a silent wildcard.
18. As a drone integrator, I want an unused command parameter left non-zero answered `DENIED`, so that a Client that misreads the parameter layout fails fast.
19. As a drone integrator, I want a parameter left at NaN still read as the wildcard, so that the documented tolerance for NaN keeps working.
20. As a drone integrator, I want `PAYLOAD_STATE` to carry `change_source` and the requester of the most recent lifecycle change, so that I can see whether my request, another Client's, the Function itself, or policy moved the Function.
21. As a drone integrator, I want a self-activating Function's own action reported as its own change, so that a proximity store detonating without a request is not attributed to whoever armed it.
22. As a drone integrator, I want `ACCEPTED` reported when a request is granted, so that a Client built from the sequence diagrams sees the acknowledgement it expects before `EXECUTING`.
23. As a drone integrator, I want `EXECUTING` to occupy real time, so that progress, a cancellation and a pre-emption are observable rather than instantaneous.
24. As a drone integrator, I want an Activation that a fault ends to report `FAILED` with `FAULT`, so that a failed Activation is not indistinguishable from a successful one.
25. As a drone integrator, I want a stop that ends an outstanding Activation to report `CANCELLED` with `PREEMPTED` and to name the stopper, so that I learn my Activation was ended and by whom.
26. As a drone integrator, I want a cancellation answered within the declared bound with `CANCEL_REFUSED` when the device has not decided, so that I am never left without an answer while the decision is pending.
27. As a drone integrator, I want a cancellation decided after that bound still to take effect and be reported, so that a late decision is not lost.
28. As a drone integrator, I want `CANCELLING` to appear while a cancellation is being decided, so that the stage vocabulary the diagrams use is actually exercised.
29. As a drone integrator, I want a `CONTINUOUS` Function to report `ACTIVE` and to complete `ACTIVATE` once operation has started and `DEACTIVATE` once it has stopped, so that a continuously-operating payload can be simulated at all.
30. As a drone integrator, I want an `INDEFINITE` Function never to report `COMPLETED`, so that an indefinitely repeatable Function is not mistaken for a spent one.
31. As a drone integrator, I want a shared-pool storage reading on the wire, so that the shared-resource story in the diagrams is visible without a payload catalogue.
32. As a drone integrator, I want the report-before-acknowledgement ordering to stay legal, so that the fix pass does not churn an ordering the spec permits.
33. As a verification engineer, I want every one of these behaviours provable at the Payload Manager core seam with an injected clock, so that cadences and durations are proven without waiting in real time.
34. As a verification engineer, I want a Bench link capture of the traffic a host test cannot prove, so that `STATUSTEXT`, the new `COMMAND_ACK` results and the `CONTINUOUS` timings are proven as a Client actually receives them.
35. As a verification engineer, I want the whole host suite and a capture re-run after the dialect base is swapped, so that a change to the standard half is proven not to have moved anything.
36. As a maintainer, I want both halves of the dialect pinned by commit and file hash, so that a clean clone on another machine generates the same headers.
37. As a maintainer, I want the standard half taken from mainline MAVLink rather than an installed library copy, so that the definitions we build match the ones MAVLink-M documents against.
38. As a maintainer, I want Events and Component Metadata recorded as now expressible but deliberately unimplemented, so that nobody re-discovers them as a mystery gap.
39. As a maintainer, I want each deliberate departure from a diagram recorded with the clause that permits it, so that the next reader does not mistake latitude for a bug.
40. As a maintainer, I want the emit batch and operation-record capacities treated as capacities rather than contract, so that growing them for this pass does not read as a protocol change.
41. As a future simulated payload, I want the Activation duration to be a row of the payload table scaled by the existing bench knob, so that a new payload picks its own timings and a capture still runs fast.
42. As an auditor, I want every behaviour in this pass traced to a named section of `deps/mavlink-military/docs/en/services/generic_payload.md`, so that conformance is checkable against vendored text rather than against anyone's summary.
43. As an agent picking up a ticket, I want each fix stated as the clause it satisfies and the emitted frame that proves it, so that I can implement and verify without re-reading the whole protocol.

## Implementation Decisions

- **One seam, unchanged.** Everything is built and tested at the Payload Manager core seam the host
  suites already use: a payload table and an injected clock in, inbound messages and ticks in, emitted
  messages out. No new seam is introduced. Assertions are on emitted frames only.
- **Resend replays the record.** The operation record grows to hold the final stage, result and
  `result_time_usec` it last reported, and a repeat under a recorded key is answered from the record
  rather than with a fixed duplicate pair. `UNKNOWN` plus `DUPLICATE` remains, but only for the two cases
  the spec assigns it: a field other than the key differing, or a key still recognised whose outcome is
  no longer held. Generic operations carry no `output`, so the recorded output stays empty for them and
  no 64-byte canonical-JSON buffer is added until profile operations arrive.
- **The record is created early and never re-checked.** A request is recorded as soon as it passes the
  first three steps of the Processing Order, whether or not any status has been sent for it, and a repeat
  under a recorded key is neither executed nor re-checked. This is what makes story 1 work after a lost
  final status.
- **Operation-record and emit-batch capacities grow, and stay capacities.** The record set is too small to
  hold outcomes for a link that resends, and one granted request can now emit an acknowledgement, a state
  report, a resource report and a `COMMAND_ACK`. Both limits are raised as needed and remain documented as
  implementation capacities, not contract.
- **The probe becomes a refusal.** `operation = NONE` is answered `REJECTED` with `UNSUPPORTED`, per step
  6 of the Processing Order, and still carries `current_instance_epoch`. This is a wire-visible change to
  the probe, so the bench Client and the drone-side Client both have to stop reading `SUCCESS` from it.
- **Stale Instances are refused, and epoch 0 is stale.** A new request naming epoch 0 or a non-matching
  epoch is answered `REJECTED` with `STALE_INSTANCE`; a request already accepted when the Instance goes
  away ends `FAILED` with `STALE_INSTANCE` and is never carried out on the replacement. The bench harness
  stops sending epoch 0 so that its own requests are addressed rather than refused.
- **Scheduling moves from rules to records.** The rule table stays the install surface with its existing
  identity semantics — same message id plus full selector tuple replaces, `-1` removes the identical rule
  even when its target has gone, `0` restores the Payload type's default — but emission resolves which
  rules match each record and gives that record one schedule at the shortest matching interval.
- **Capacity becomes a refusal with a budget behind it.** One configured output path, the Bench link, gains
  a periodic budget, a reserve for command, protocol, change-driven and safety-relevant traffic, and a
  maximum inventory a wildcard can select. Before accepting a positive interval the manager computes the
  worst-case load of the whole schedule and, over budget, answers `TEMPORARILY_REJECTED` leaving existing
  rules unchanged — replacing the current evict-the-oldest behaviour. The budget is a configured number
  rather than an infinite one so that the refusal and the suspension path are reachable in a test and on
  the bench.
- **Suspension reports itself.** A rate-limited `STATUSTEXT` is emitted when a rule is suspended or resumed
  for capacity, which makes `STATUSTEXT` a kind the manager can emit for the first time.
- **The manager's result set grows.** `FAILED` and `DENIED` join the results it can send, mapped exactly as
  the Command Results table maps them: `FAILED` for a query or a non-`-1` rate naming a Payload, Function
  or record that does not exist; `DENIED` for a selector or interval that is non-finite, fractional,
  reserved, out of range, or for an unused parameter that is not the permitted zero or NaN. A wildcard
  matching nothing stays `ACCEPTED` with no reports. `UNSUPPORTED` and the carrier-only result stay.
- **`change_source` is populated.** `PAYLOAD_STATE` reports the source of the most recent lifecycle change
  and the requester behind it where a request caused it, and names the Function itself for a self-activating
  change. The field stops being permanently unset.
- **Activations get a duration.** Each Function's configuration gains an Activation duration, scaled by the
  same bench knob that already compresses the Safe separation timer, so a capture can run at full speed or
  compressed and a new Payload row sets its own timings. A duration of zero preserves the current
  next-tick behaviour for rows that want it.
- **With a duration, the stage sequence becomes the documented one.** A granted generic operation reports
  `ACCEPTED`, then `EXECUTING`, then its final `COMPLETED` with `SUCCESS`. `RECEIVED` stays unused. The
  discipline that a refusal is never reported under a key for which `ACCEPTED` or `EXECUTING` has already
  been reported is honoured, and the manager emits only stage-and-result pairs the dialect declares valid,
  since a receiver discards any other pair and treats the outcome as unknown.
- **A fault can end an Activation.** With an interval to end, an Activation a fault ends reports `FAILED`
  with `FAULT` instead of completing. The existing Fail-safe behaviour of refusing new operations while it
  holds is unchanged.
- **Cancellation gets room to exist.** `PAYLOAD_OPERATION_CANCEL` is answered within the declared bound,
  `CANCEL_REFUSED` at that bound when the device has not decided, `CANCELLING` while a decision is pending,
  and `CANCELLED` when it lands; a decision after the bound still takes effect and is reported. A stop that
  ends an outstanding Activation keeps its already-conforming shape: `CANCELLED` with `PREEMPTED`, naming
  the stopper and the change source.
- **The unused patterns are exercised.** `INDEFINITE` is added and never reports `COMPLETED`. `CONTINUOUS`
  is added: `ACTIVATE` completes once operation has started, `DEACTIVATE` once it has stopped, with the
  Function reporting `ACTIVE` between them and `ARMED` or `INACTIVE` after the stop, and no resource report,
  since a finite Unit pool does not describe continuous operation. A Function is configured
  genuinely self-activating so that a state change arrives without a request and is attributed to the
  Function.
- **The shared-pool storage reading goes on the wire as a measurement.** The `STORAGE_INFORMATION` kind is
  exercised through `PAYLOAD_MEASUREMENT` on a row with a shared pool, so the shared-resource idea is
  visible without pulling typed profile actions into scope.
- **The dialect base is pinned and taken from mainline.** The generation step stops sourcing the standard
  half from an installed library copy and takes it from mainline MAVLink definitions, with both halves
  pinned by commit and by file hash the way the military half already is. This brings in the Events family
  and the Component-Information messages that MAVLink-M documents against. The dialect headers stay
  generated and uncommitted, per ADR-0003.
- **Latitude is recorded, not silently taken.** The places where the spec permits our current behaviour are
  documented with the permitting clause: `ACCEPTED` is never mandated, only shown; the last Unit of a
  `MULTIPLE` Function may end `COMPLETED` because the clause reads "ARMED while the function stays armed,
  and COMPLETED once it no longer does"; a Replenished Function may lift to `DISARMED` rather than
  `INACTIVE`; the catalogue may answer `UNAVAILABLE` with an all-zero manifest digest; and a report may
  precede its `COMMAND_ACK` because that acknowledgement neither acknowledges nor delimits reports.
- **The Inhibit gate stays keyed to arming, and that is a flagged latitude.** Step 13 refuses an operation
  that an "active or indeterminate inhibition prevents **and its catalogue entry lists the operation in
  `prevents`**" — so which operations an Inhibit record covers is catalogue data, and with no catalogue
  published (ADR-0005) we have no `prevents` list to consult. We keep refusing `ARM` while a window or a
  fault holds, and we extend the condition to the indeterminate case. This sits against the evident intent
  of the diagram that refuses an `ACTIVATE` under an active interlock, so it is called out in the interface
  control document rather than passed over.
- **Existing ADRs hold.** Per-Function arming (ADR-0004) is untouched; because the bomb does not advertise
  protective (ADR-0007), the protective clauses of the pattern table stay unexercised by the bomb row and
  are demonstrated by whichever row carries them.

## Testing Decisions

- **Test external behaviour only.** Every assertion is on the frames the core emits — kind, stage, result,
  selector fields, `report_sequence`, epoch fields, `change_source` — never on internal fields or byte
  counts. This is the rule the existing suites already state in their own header comments, and it is what
  lets a behaviour change be proven without restating the implementation.
- **The injected clock is the instrument for anything time-shaped.** It already proves the half-validity
  cadence of the Renewal duty and its three-period tail; it is what proves Activation durations, the
  `ACCEPTED`-to-`EXECUTING` to completion sequence, cancellation bounds, the shortest-interval-wins
  schedule, and the Replenishment path, none of which should be tested by sleeping.
- **Modules tested.** The Payload Manager core, at every one of the eight fixes and every new pattern. The
  generation and pinning change is tested by regenerating and running the whole host suite green, not by a
  new test of its own.
- **Prior art to follow.** The renewal suite, for clock-walking cadence and the tail; the Safe separation
  suite, for an Inhibit record with a countdown measurement; the fault-injection suite, for a fault
  expressed across health, availability and an Inhibit record; and the fault-timer test that asserts a
  timer reads the numbers on its own row rather than a hard-coded expectation — that last one is the model
  for asserting durations, budgets and bounds from the payload table so a changed row changes the expectation.
- **New suites expected** for: the resend and recorded-status replay; the Command Results mapping including
  `FAILED`, `DENIED` and the NaN and fractional cases; Stream rule resolution and capacity refusal and
  suspension; and the new activation patterns with cancellation and pre-emption.
- **The Bench link capture is the acceptance gate only for what a host test cannot prove** — that
  `STATUSTEXT` reaches the wire, that the new `COMMAND_ACK` results and the probe refusal are what a Client
  reads, that `TEMPORARILY_REJECTED` is visible to a Client that over-subscribes, and that a `CONTINUOUS`
  Function's `ACTIVE` interval has the configured length. The existing capture scripts and their written-up
  logs are the prior art, and the capture stays scripted and stdlib-only.
- **A mutation check on the new time-shaped tests**, as used before: change a configured duration or budget
  and the suite must go red, otherwise the test has proven nothing about the number.

## Out of Scope

- Events on the wire. The base swap makes the Events family expressible; implementing it, with its sequence
  tracking and request-for-missed-events exchange, is follow-on work.
- The payload catalogue and Component Metadata: no MAVFTP, no `COMPONENT_INFORMATION` exchange, no published
  catalogue with a `prevents` list. The catalogue stays deliberately absent per ADR-0005, so the digest and
  `UNAVAILABLE` answers stay as they are.
- Typed profile operations, properties, service bindings and relayed operations — and therefore the
  canonical-JSON `input` and `output` payloads and the oversized-output result. Generic operations only.
- Gateways, routers and multiple Payload Managers; control arbitration and operator control; the ESAD track
  below the connector per ADR-0002; and mission items for payload operations.
- Changes to signing, to the Bench link's role, and to the identity of the bomb, firearm and dropper rows.
- Redoing the hardware verification that is already banked. Only traffic this pass changes gets a fresh
  capture.
- Multi-Client behaviour beyond one Client on the Bench link, including pre-emption between different
  requesters, which needs a second Client to be interesting.

## Further Notes

- `deps/mavlink-military/docs/en/services/generic_payload.md` is the authority for this pass and is already in the repo at the
  dialect pin, so every claim in it is checkable offline and version-locked. Section names used above —
  *Operations*, *Processing Order*, *Stops*, *Instance Changes*, *Repeated Requests and Records*,
  *Querying and Streaming Reports*, *Command Results*, *Incomplete Exchanges*, *Report Renewal and Display*,
  *Discovery* — are the citations tickets should carry. `deps/mavlink-military/docs/en/services/payload_metadata.md` covers the
  catalogue material left out of scope.
- The sequence diagrams stay useful and stay in the interface control document map, but they are now known
  to be illustrations, not the contract. Two specific misreadings to correct wherever they appear: the
  diagrams show `ACCEPTED` as though it were required, and they show an acknowledgement before a report as
  though the order were fixed. Neither is.
- One diagram difference is worth restating plainly because it was previously logged as a deviation: at
  exhaustion a `MULTIPLE` Function ends `COMPLETED` here, and the pattern clause permits exactly that. The
  diagram drew the other permitted reading, where the Function stays `ARMED`. The interface control document
  should say which reading each payload row takes.
- The epoch-probe change and the epoch-0 staleness rule are the two items in this pass that a Client on the
  other end of the connector has to be changed for, not just the simulator. The bench harness needs it
  first, and the drone-side payload-control server needs the same fix before a live run.
- Sourcing the standard half from mainline MAVLink is a base change, not a bump: the whole standard half of
  the generated headers is regenerated. The messages already in use — heartbeat, the two command messages,
  time synchronisation, status text — are stable ones, but the claim is proven by a green host suite plus a
  capture, not assumed.
- The eight fixes are independent enough to ticket separately, except that the cancellation and pre-emption
  work and the `CONTINUOUS` pattern both want the Activation duration landed first, and the capacity work
  wants the Stream-rule resolution landed first.
