# Client simulator: a driven Bench link

Status: ready-for-agent

## Problem Statement

The Payload Manager on the bench has been proven on the wire by scripted captures: a program sends a
fixed sequence, asserts what arrived, and exits. That is good evidence and a poor way to *learn* the
protocol. There is no tool the operator can hold open, press a key, send one `ARM` or `ACTIVATE`, and
watch the whole exchange happen — the acknowledgement, the stage reports, the state change, the timing.
Every question that starts with "what happens if I press this twice, or too early, or on the other
payload row?" currently costs a new script.

The operator also has no numbers. The device answers, but nothing in the loop says how long it took,
whether the answer time is steady, or whether the two clocks agree. The simulator is where
`TIMESYNC` finally gets used by a Client.

And because the whole point of the MAVLink-M payload interface is that a drone speaks one protocol to
any payload, the tool must not be told in advance what it is talking to. It has to discover the
Functions from the wire and build its own controls from what it finds.

## Solution

A single interactive Client simulator on the Bench link. On startup it greets the device, runs the
dialect's discovery sequence, and builds a catalogue of Payloads and Functions from what the device
advertises. It then draws a fixed-region terminal interface — device panel, Function table, last
exchange, stream rates, and a bounded exchange log — where each key press sends exactly one thing and
only the areas whose values changed are rewritten.

Everything the operator does is recorded. Every frame that arrives is recorded. A run leaves behind a
raw event log and a computed metrics file, so "that felt slower today" becomes a comparison against the
previous run's numbers. The same tool runs headless from a key script with inline expectations, which
makes a driven flow repeatable and checkable without a human at the keyboard.

Nothing about it is specific to the dropper row. A foreign MAVLink-M payload that advertises different
Functions gets a different set of controls from the same build, with no reconfiguration.

## User Stories

1. As an operator, I want the simulator to discover the Payloads and Functions from the wire, so that I can point it at any compliant payload without editing anything.
2. As an operator, I want the controls to be built from what the device advertises, so that a payload with three Functions never offers me keys for Functions it does not have.
3. As an operator, I want a Function table with Display labels rather than bare numbers, so that I know which row is `marker-light` and which is `grapple`.
4. As an operator, I want to select a Function and then press a key for `ARM`, `ACTIVATE`, `DEACTIVATE` or `DISARM`, so that one keystroke sequence drives one lifecycle change.
5. As an operator, I want to cancel a running request, so that I can see the cancellation stages rather than only the ones a script happened to record.
6. As an operator, I want the panel to tell me the device accepted my request before the stage reports arrive, so that I can tell a lost request from a slow Function.
7. As an operator, I want refusals on screen with their reason, so that I learn which refusals are mine and which belong to the device.
8. As an operator, I want to deliberately send a stale `Instance` epoch, so that I can watch `STALE_INSTANCE` arrive on the wire instead of trusting a host test.
9. As an operator, I want to deliberately name a Payload that does not exist, so that I can watch `INVALID_TARGET` arrive.
10. As an operator, I want a round-trip time for every command I send, so that I can see what an acknowledgement costs on this link.
11. As an operator, I want stage-to-stage timing shown separately from command round-trip time, so that I do not read the device's 100 ms tick as link latency.
12. As an operator, I want a clock offset with its bound, so that I can read device timestamps against my own clock and know how much to trust them.
13. As an operator, I want the clock offset re-estimated while the session runs, so that drift shows up rather than being assumed away.
14. As an operator, I want a `TIMESYNC` key, so that I can re-request the offset at a moment I choose.
15. As an operator, I want measured report cadence beside the rate I installed, so that I can see the installed rate and the delivered rate disagree and know by how much.
16. As an operator, I want report jitter, so that I can tell a steady schedule from one the device is squeezing.
17. As an operator, I want to cycle the state report rate through a ladder of whole values, so that I can watch the link budget respond without typing numbers.
18. As an operator, I want to switch each report kind on and off, so that I can watch unsolicited traffic appear and disappear on demand.
19. As an operator, I want each enabled report kind to have its own panel, so that a new report adds an area instead of scrolling what I was reading.
20. As an operator, I want the Function table to update in place, so that a 50 Hz stream does not push the screen off the top.
21. As an operator, I want only the changed values to be rewritten, so that the interface stays readable while reports flood in.
22. As an operator, I want a bounded exchange log that scrolls inside its own panel, so that the important exchanges are readable and nothing else moves.
23. As an operator, I want the flood of periodic state reports kept out of the exchange log, so that the log holds commands, acknowledgements, stage changes and refusals.
24. As an operator, I want to freeze the display without stopping the recording, so that I can read a panel while the stream keeps running behind it.
25. As an operator, I want the interface to survive a terminal resize, so that a resized window does not garble the panels.
26. As an operator, I want to see how old the device's own heartbeat is, so that I have a liveness reading that does not depend on my own traffic.
27. As an operator, I want a distinct stale mark on a Function whose reports have stopped, so that I never mistake "quiet" for "unchanged".
28. As an operator, I want a Function that has never reported to look different again from one that went stale, so that I can tell a missing Function from a dropped stream.
29. As an operator, I want the tool to re-discover on its own when the device's `Instance` epoch moves, so that I am not sending operations at a dead epoch after a restart.
30. As an operator, I want my Stream rules reinstalled when the `manager_epoch` moves, so that a device restart does not leave me silently un-streamed.
31. As an operator, I want a manual re-discovery key, so that I can rebuild the catalogue after plugging a different payload in.
32. As an operator, I want a census of every message kind seen at exit, including unknown ids by number, so that I find out when a payload says something the simulator cannot decode.
33. As an operator, I want an honest link-down state, so that an unplugged cable is not reported as a slow device.
34. As an operator, I want the port to be found for me, so that I do not have to look up which device node this board appeared as.
35. As an operator, I want a clear failure when something else already holds the Bench link, so that I know to close the capture harness.
36. As an engineer, I want every run recorded as raw events and computed metrics, so that I can compare two runs instead of remembering them.
37. As an engineer, I want raw frame bytes in the event record, so that an old log can be re-decoded after the simulator learns a new message.
38. As an engineer, I want the measurement and the interpretation in separate files, so that changing the latency definition never invalidates the raw capture.
39. As an engineer, I want to replay a flow from a key script with inline expectations, so that a flow I proved once stays proved.
40. As an engineer, I want a replay that fails on the first unmet expectation, so that a regression stops the run rather than hiding in a log.
41. As an engineer, I want the unattended startup mode to keep its name, so that evidence written against it still runs.
42. As an engineer, I want an offline self-check that needs no board, so that I can verify encoding, decoding and the clock math on a machine with nothing attached.
43. As an engineer, I want the Python dialect to be regenerated from the pinned definitions by one command, so that the module is reproducible on a fresh clone.
44. As an engineer, I want the Python dependencies declared and pinned, so that a clean checkout runs without guesswork.
45. As an integrator, I want to point the same tool at a foreign implementation over a network endpoint, so that interoperability testing does not need a serial cable.
46. As an integrator, I want the discovery ladder to degrade loudly, so that a payload which describes nothing still runs but is labelled as inferred rather than advertised.
47. As an integrator, I want a warning when a frame arrives in the older wire version, so that a v1-only device is visible rather than silently mis-decoded.
48. As an integrator, I want the simulator to hold one identity, so that what it puts on the wire looks like what a real flight computer would put on the wire.
49. As a reviewer, I want the simulator's observed behaviour to match the documented patterns, so that a disagreement between the tool and the interface documents is treated as a finding.
50. As a reviewer, I want the clock field convention the device actually uses to be written down, so that nobody reads the two timestamps swapped.
51. As a new engineer, I want the key legend on screen, so that I can drive the tool without reading its source.
52. As a new engineer, I want the tool to show which Function is selected, so that I cannot press an operation at the wrong row by accident.

## Implementation Decisions

### Shape and dependencies

- Built on pymavlink as the MAVLink layer, using the generated dialect's own pack and unpack functions
  rather than hand-rolled framing. The hand-rolled framing in the earlier startup client is retired.
- The Python dialect module is generated output: not committed, regenerated by one command that
  verifies the same pinned library and definition content the C header generation verifies. This follows
  the existing decision that the dialect is generated and never vendored.
- Python dependencies are declared and pinned, including the serial transport, which is currently
  missing from the environment and prevents the existing stub from opening the Bench link at all.
- MAVLink 2 only. A frame arriving in the older version is decoded where possible and warned about.
  Message signing stays out of scope, consistent with the decision that keeps it behind a default-off
  switch.

### Identity and threads

- One identity for the whole tool: one system id, one component id, used for queries, Stream rules and
  operations alike. The component id defaults to the one the existing stub uses, standing in for the
  flight computer, and is overridable so two simulators can coexist.
- Two threads. One reader thread takes frames off the link and puts them on a queue. The main thread
  reads keys, applies the queue, and owns every send. A send lock guards the link so a keystroke can
  never interleave with a report mid-frame.
- The outbound heartbeat runs at one hertz from the reader loop's own timeout. The device ignores
  inbound heartbeats — its link-up signal is the modem line state, not the heartbeat — so the outbound
  beat exists for real peers and gateways, while the *age of the device's* heartbeat is the simulator's
  own liveness view.

### Discovery

- Discovery follows the dialect's documented order: component metadata, catalogue status, then
  `PAYLOAD_INFO` for all Functions. A component metadata refusal is tolerated, not fatal, and is
  reported as the refusal it is.
- The catalogue is deliberately absent on this device, which answers catalogue status as unavailable.
  The simulator therefore treats `PAYLOAD_INFO` as the authority, which is exactly the fallback the
  catalogue state names.
- Discovery is a three-rung ladder, and the run records which rung it landed on:
  1. the wildcard `PAYLOAD_INFO` request;
  2. failing that, `PAYLOAD_INFO` frames arriving unsolicited, which the contract says the manager
     sends after startup and on every change;
  3. failing that, Function rows built from the `payload_id` and `function_id` pairs seen in arriving
     state reports, each row labelled **observed, not advertised**.
- The third rung is a labelled degradation, not a silent substitute. Without `PAYLOAD_INFO` the tool
  has no `activation_pattern`, no `capability_flags`, no `function_type` and no `descriptor_revision`,
  so it keeps every key pressable for interop but shows renewal duty as unknown.
- Re-discovery runs automatically when an unseen Payload answers, when an `Instance` epoch moves, and
  on a manual key. The simulator also watches `manager_epoch` and reinstalls its Stream rules when it
  moves, because that is the documented client obligation.
- `descriptor_revision` is read as unknown whenever it is zero, which is what this device always sends.
  The simulator keeps one `descriptor_revision` value for the whole session, because a repeated request
  under one key carrying a different value is refused as a profile mismatch by design.

### Controls

- Select then act. A digit selects a Function from the table, `p` cycles Payloads when more than one
  has answered, and uppercase letters drive the lifecycle: `A` arm, `T` activate, `D` deactivate,
  `S` disarm, `X` cancel. Lowercase letters are global. A dash prefix introduces a report-kind toggle.
  Digits are selectors only.
- Two deliberate misbehaviour keys exist so refusals can be witnessed: one sends epoch zero, one names a
  Payload that cannot exist.
- The periodic state rate is a ladder cycled by one key — 50, 25, 10, 1 hertz — and the choice is shown
  before the command goes out. There is no typed numeric entry, so no line editor.
- Each of the four other report kinds has its own toggle, which installs and removes its own Stream rule.
- Every key press prints what is about to be sent, so a mis-press is visible before it becomes a state
  change.

### Terminal interface

- Plain terminal escape codes, no curses. Cursor positioning is owned by the tool, regions carry dirty
  flags, and only changed cells are rewritten.
- The layout is fixed regions: device panel, Function table, last exchange, stream rates, and one
  bounded exchange log. Enabling a report kind adds a region; disabling it removes that region. Nothing
  else moves when a region appears.
- Rendering is coalesced to about ten hertz regardless of stream rate. The device's own ladder cannot
  move faster than its 100 ms tick, and the raw log still records every frame at full rate.
- Terminal resize is handled: one signal, one re-layout and full redraw.
- Freezing pauses the *render*. The model and the recording keep running, and unpausing jumps to the
  present.
- Staleness per Function row uses the report's own validity period when it carries one, twice the
  installed interval when it does not, and "never reported" as a third state. `PAYLOAD_INFO` carries no
  validity period at all, so a single rule would break on it.
- At exit the tool prints a census of every message kind seen, with unknown ids listed by number.

### Timing and latency

- All latency is measured on the host clock, and every printed number is labelled as host-side, because
  the USB-to-serial hop is invisible at both ends.
- Per exchange the simulator reports: command to acknowledgement, command to first stage report, and the
  stage-to-stage deltas. The last group is reported separately from the first because stage changes are
  quantized to the device's 100 ms tick and acknowledgements are not — the device handles an inbound
  frame inline.
- Clock synchronisation runs as a short burst at startup, roughly eight requests, with the best estimate
  taken from the lowest round-trip sample and the spread printed, then re-estimated at a fixed interval
  for the rest of the session. Only one device timestamp comes back per exchange, so the output is an
  offset plus a bound, never a bare offset.
- The simulator follows the field convention this firmware and the interface control document use: the
  reply mirrors the request in one field and carries the device clock in the other, in nanoseconds. The
  dialect's own field descriptions say the reverse; that divergence is written down rather than silently
  worked around.

### Recording

- One output directory per run, under a stamp of the run's start time, with the destination overridable.
  The default location follows the repository convention for run artifacts, so a run worth keeping
  becomes evidence by being committed.
- Two files. The event record holds raw observations only: host microsecond stamp, direction, message
  kind, the decoded fields that matter, the key press that caused it where one did, and the raw frame
  hex. The metrics record holds the computed numbers, per exchange and per cadence window.
- A run also prints a summary at exit, whether it was driven by hand or by script.

### Modes

- Interactive mode draws the interface.
- Scripted mode takes a key sequence with inline expectations, written so a step reads like the flow it
  drives, and exits non-zero at the first unmet expectation or at a silent link. It draws the interface
  when its output is a terminal and prints the summary alone when it is not.
- The unattended startup mode keeps its existing name, so the evidence already written against it still
  runs, and asserts the clock echo and that the clock reply targets the requester.
- An offline self-check runs with no board attached, exercising encode and decode, the catalogue ladder,
  the key map, the clock math and the record format.

### Code shape

- One entry point plus a small set of modules for the catalogue, the key map, the clock, the interface,
  and the recording. Version-control ignore rules widen so the modules are tracked the way the entry
  point is.
- The serial transport, the catalogue and the interface are separate objects so the first can be
  replaced by a fake link and the second by a hand-built catalogue in tests.

## Testing Decisions

- A good test here asserts external behaviour only: the frames the simulator puts on the wire, the event
  and metrics rows it records, the changed cells it asks the terminal to rewrite, and the exit status it
  produces. No test reaches into a queue, a lock or a struct field.
- One seam carries the feature: the session seam. A test feeds inbound frames and a key script into a
  run with no serial port and no terminal, and asserts on the three outputs above. The serial driver and
  the terminal renderer sit outside it.
- Inside that seam, the screen diff is tested as a pure function: previous screen model plus a new
  observation in, the list of changed cells out. This is what protects the requirement that only the
  affected area is rewritten, which otherwise regresses invisibly.
- The host clock is injected, so clock offset, round-trip bound, cadence and jitter are asserted against
  known values instead of being measured.
- Modules tested through the seam: catalogue and the three-rung discovery ladder, key map and selection,
  clock and offset math, latency and cadence metrics, the record format, staleness rules, and the
  interface diff.
- Tests use the standard library's unit test runner, since the environment has no test framework for
  Python. A new make target runs them alongside the existing host suites rather than inside them.
- Prior art: the 24 host suites, one behaviour per suite, at the library seam; the earlier startup
  client's offline self-check, which proved encode and decode with no port open; and the bench capture
  scripts, whose style is one labelled wire observation per claim — "13 / 13" meaning thirteen
  observations made and thirteen seen, which is the same discipline these tests apply to a fake link.
- The live Bench-link run stays a human acceptance run, not an automated test: a scripted drive of the
  dropper row that lands a clock offset with its bound, `ARM` to `ACTIVATE` to `DEACTIVATE` to `DISARM`
  on one Function with per-transition latency, a renewal case on the continuous Function, cadence and
  jitter against the installed state rate, and the catalogue printout for all three Functions.

## Out of Scope

- Changing the firmware to push `PAYLOAD_INFO` and catalogue status after startup. That is logged as a
  conformance finding of its own; the simulator implements the rung and simply never sees it fire on
  this device.
- The payload catalogue itself and any file transfer behind it.
- Message signing, and anything that needs an authenticated link.
- Multi-Client behaviour on one Bench link: pre-emption, arbitration between requesters, or two
  simulators sharing the connector. One link serves one Client at a time.
- Older wire version support beyond decoding what arrives and warning about it.
- Plotting, dashboards beyond the fixed regions, and any long-term storage of metrics between runs.
- Automatic reconnect after a link-down, and any background retry policy.
- A configuration file for key bindings or rates. The legend is fixed and the rates are a ladder.
- Regression runs across every payload row and firmware image. The acceptance run is the dropper row;
  the tool is wire-driven so other rows work, and proving them is separate work.

## Further Notes

- The clock field divergence is the one thing most likely to bite a later reader: this firmware mirrors
  the request in one field and reports its own clock in the other, in nanoseconds, while the dialect's
  field descriptions say the opposite. The firmware, its host suite, the capture evidence and the
  interface control document all agree with each other. A simulator written straight from the dialect
  descriptions would read its own timestamp back as the device clock.
- Two device facts bound what any latency number can mean, and the interface should say so rather than
  imply otherwise: the device handles an inbound frame inline, so an acknowledgement is not tick-delayed,
  while stage changes land on 100 ms boundaries, which caps one Function at roughly ten hertz no matter
  what rate a Stream rule installs.
- Respect the existing decisions in this area: the payload owns its Payload Manager and one component id
  per Payload; the catalogue is deliberately absent with `PAYLOAD_INFO` as the documented fallback; the
  dialect is generated and never vendored; signing sits behind a default-off switch.
- Vocabulary follows the repository glossary: Bench link, Stream rule, Renewal duty, Instance,
  manager epoch, Display label, Fail-safe. The avoided words — subscription, keep-alive, boot id,
  console — stay avoided in the interface text as well as in this spec.
- The pattern deck under the documentation tree is the reference for what correct traffic looks like.
  Where the simulator disagrees with it, the disagreement is a finding to raise, not something to work
  around in the tool.
