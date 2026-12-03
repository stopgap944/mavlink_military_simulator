# Generic Payload Manager for the simulated payload

Status: implemented — thirteen of fourteen tickets done on `spec/generic-payload-manager`, the
fourteenth open on one point only (the stored epoch has never been shown to survive a physical
power cycle). Host suite ten binaries green; the wire surface is captured from four flashed images
— bomb, firearm, dropper and fault — with the reboot seen as a link gap and both epochs moving
forward. What remains unproven on hardware is listed in `docs/interface-control-document.md` §17.

## Problem Statement

The Teensy 4.0 bench device speaks the MAVLink-M ESAD-specific messages, sending `ESAD_STATE` and
receiving `ESAD_ARMING` over the USB link that stands in for the drone-to-payload connector. That
puts the ESAD detail on the wrong side of the connector: the drone is meant to speak one uniform
protocol to any payload, while the real arming hardware below the payload's own boundary uses a
strict, well-established comms spec that its manufacturers will not replace. The ESAD message set is
also incomplete for the operations that matter — it has no way to command detonation and no status
value covering every state a store can hold.

Meanwhile the library has moved on: the dialect gained a generic payload protocol, and the pinned
copy of the library in this repo predates it. A payload cannot present itself as a discoverable,
operable thing to a drone without speaking that protocol, and today the repo cannot even build from a
clean clone because the generated headers are neither committed nor reproducibly produced.

The user wants this firmware to simulate a payload that a drone can enumerate, arm, fire and monitor
using the generic payload messages alone — and to be reusable as the base for three different kinds
of simulated payload.

## Solution

The Teensy becomes its own **Payload Manager**: it sits on the payload side of the connector, owns
its `payload_id` and `function_id` values, publishes them, answers queries, and processes operation
requests. Generic payload traffic is the only thing on the connector; the ESAD-specific messages drop
below it and become a device detail, debug-only.

One firmware image presents one Payload with a compile-selected configuration table. Three
configurations exist — firearm, bomb, dropper. Each Payload exposes its behaviours as Functions, with
a **Mode** being a Function of its own: the firearm has semi-auto and full-auto, the bomb has
command-detonate and proximity, the dropper has a single release Function. Arming is per Function and
nothing fans out, so the drone can arm one Mode and not the other, and changing which Mode an
operator input drives sends nothing to the payload at all.

State is reported on the dialect's four independent axes rather than in one ladder word: activation
state, availability, health and data quality. The safe-separation window the operator needs a
countdown for is reported as an inhibition plus a linked remaining-time measurement, which is the
shape the dialect designed for exactly this case.

## User Stories

1. As a drone integrator, I want the Teensy to present itself as a Payload Manager rather than as a device reporting to one, so that the same code shape works whether the payload is a store, a dropper or a weapon.
2. As a drone integrator, I want each Payload to own its own component id on the connector, so that the uniform wire format is a property of the connector rather than of the drone.
3. As a drone integrator, I want a one-to-one pairing between a drone and a payload, so that I never have to reason about a gateway or a router on the bench link.
4. As a drone integrator, I want to enumerate every Function a payload offers by requesting `PAYLOAD_INFO` with wildcard selectors, so that I do not have to be pre-programmed with the payload's capabilities.
5. As a drone integrator, I want `PAYLOAD_CATALOGUE_STATUS` to tell me how many payloads and functions to expect, so that I can tell a complete enumeration from a partial one.
6. As a drone integrator, I want each Function's capability flags to name the generic operations it accepts, so that I can offer an operator only the controls that exist.
7. As a drone integrator, I want the activation pattern of each Function, so that I know whether one activation spends something or can be repeated.
8. As a drone integrator, I want display labels on every payload and function, so that an operator sees "full-auto" rather than a bare numeric selector.
9. As a payload vendor, I want my payload's private function type named by a reverse-domain key recorded in the interface document, so that a `VENDOR_DEFINED` type is not a mystery to whoever integrates me.
10. As a bench tester, I want generic payload traffic to be the only thing on the USB connector, so that a log of the connector is a true record of what a drone would see.
11. As a bench tester, I want the ESAD-specific messages available on a debug link at most, so that the device-side detail is still observable without polluting the contract.
12. As a firmware developer, I want one firmware image to simulate any of three payload types by compile-time configuration, so that the protocol work is written once and reused.
13. As a firmware developer, I want the payload's identity, function list, patterns, capability flags, validity period and resource capacity to live in one configuration table, so that adding a fourth payload type is a data change rather than new logic.
14. As a firmware developer, I want each payload type to have its own `payload_id`, so that a log says which payload type produced it without needing to know what was flashed.
15. As an operator, I want to arm and disarm each Mode independently, so that arming the store does not commit me to a Mode I did not choose.
16. As an operator, I want changing the Mode to leave arming alone, so that I never disarm a live store by moving a switch.
17. As an operator, I want `ACTIVATE` on the command-detonate Function to fire the store whether or not proximity is the selected Mode, so that I have a fallback when the proximity sensor does not acquire a target.
18. As an operator, I want the proximity Function to be self-activating, so that the store can act on its own once armed and I can see that it may.
19. As an operator, I want the semi-auto Function to spend exactly one round per activation, so that the remaining count matches what I fired.
20. As an operator, I want the full-auto Function to spend a configured burst per activation, so that a burst is one control action and one count change.
21. As an operator, I want one shared ammunition count for both firearm Modes, so that the two Modes cannot each believe they have a full magazine.
22. As an operator, I want the dropper's remaining item count, so that I know how many releases are left before the payload is empty.
23. As an operator, I want a payload that has spent its last unit to report completion rather than continuing to read as ready, so that an empty store does not look usable.
24. As an operator, I want a countdown to the end of the safe separation timer, so that I know when arming becomes available instead of guessing from silence.
25. As an operator, I want the safe separation window to appear as an inhibition, so that the refusal to arm carries a reason rather than a bare "unavailable".
26. As an operator, I want a countdown reaching zero not to be treated as proof that arming is permitted, so that a stale or lost report cannot tell me the store is ready when it is not.
27. As an operator, I want an armed state to keep refreshing itself, so that a missed transition does not leave me showing the wrong state indefinitely.
28. As an operator, I want a state change to keep refreshing for several validity periods, so that a client that was briefly out of step still sees it.
29. As a drone integrator, I want one-shot reports on `MAV_CMD_REQUEST_MESSAGE`, so that I can pull a single fresh reading without installing a stream.
30. As a drone integrator, I want periodic delivery set with `MAV_CMD_SET_MESSAGE_INTERVAL`, including wildcard selectors, removal with `-1` and restoring the default with `0`, so that the operator countdown can be streamed.
31. As a drone integrator, I want every command answered with a `COMMAND_ACK` whose result distinguishes unsupported, denied and failed, so that a mistake in my request is visible rather than silent.
32. As a drone integrator, I want an unsupported command carrier answered `COMMAND_LONG_ONLY` rather than ignored, so that my client can retry once and move on.
33. As a drone integrator, I want a repeated request under the same correlation key answered as a duplicate, so that a resend on a lossy link does not fire the store twice.
34. As a drone integrator, I want a request for an operation that does not meet a Function's lifecycle precondition refused with a wrong-state result, so that I can tell "not yet" from "not supported".
35. As a drone integrator, I want a disarm during an in-progress activation to report preemption with its cause, so that I can tell the difference between an operation that finished and one I stopped.
36. As a drone integrator, I want operation status to answer an operation request rather than a command acknowledgement, so that I follow the protocol's own correlation rules.
37. As a drone integrator, I want report freshness to use the monotonic time basis with time synchronisation handled, so that report ages are computable without a real-time clock on the device.
38. As a drone integrator, I want a restart of the payload to raise the instance epoch, so that reports from before and after the restart are never mixed into one view.
39. As a drone integrator, I want the instance epoch to survive a power cycle, so that a rebooted payload is not mistaken for an older instance and discarded.
40. As a drone integrator, I want the manager epoch to change on restart, so that I know my installed stream rules may have been dropped and can reinstall them.
41. As a payload vendor, I want a Fail-safe state that refuses operations and clears only on restart, so that a payload whose internal checks have failed cannot be commanded back into action.
42. As a bench tester, I want randomised faults with a reproducible seed, so that a surprising run can be replayed exactly.
43. As a bench tester, I want a self-clearing fault variant as well as the fail-safe variant, so that I can watch a client recover and fail again inside one log.
44. As a bench tester, I want the simulated reboot to be a real device reboot by default, so that the log shows the link dropping and coming back, which is what an integrator will actually hit.
45. As a bench tester, I want the arm delay time-scaled by a configuration factor, so that a full fault-and-rearm cycle does not cost thirty seconds of waiting, with the default factor of one showing the truth.
46. As a bench tester, I want signing behind a switch that defaults to off, so that a shared secret is not required for interoperability today but is one configuration change away.
47. As a bench tester, I want the manager to keep accepting unsigned inbound traffic while signing is off, so that a receiver does not silently drop the only traffic the bench produces.
48. As a future maintainer, I want the payload manager behaviour isolated from the board layer, so that the protocol can be tested without hardware.
49. As a future maintainer, I want the interface contract of this device in one document, so that the drone-server effort can be built from the contract rather than from this conversation.
50. As a future maintainer, I want deliberate deviations from the dialect written down, so that nobody "fixes" them later.
51. As a payload vendor, I want the private function keys and inhibit record identifiers named in the contract, so that a client can recognise them without fetching a catalogue.
52. As a drone integrator, I want the heartbeat to mirror activation state in its custom mode, so that a generic ground station shows something useful without decoding payload messages.
53. As a drone integrator, I want the payload manager to answer a probe request with no operation, so that I can learn the current instance epoch.
54. As a firmware developer, I want a clean clone of this repository to build without manual header generation steps beyond one documented script, so that a fresh checkout is not silently broken.

## Implementation Decisions

**Role and identity.** The device is its own Payload Manager, owning `payload_id` and `function_id`
values for the Payload it presents. One component id per payload; a single component presents the
several Functions of its payload rather than one component per Function. System and component ids
remain statically configured — MAVLink has no runtime assignment mechanism, and the dialect's
`MAV_CMD_DO_SET_SYS_CMP_ID` is unfinished and absent from the generated headers. `payload_id` is 10
for the firearm, 11 for the bomb, 12 for the dropper. `HEARTBEAT` keeps the generic type, invalid
autopilot and active state, with `custom_mode` mirroring the Function's activation state as a
documented convenience rather than an authority.

**Dialect provisioning.** The library submodule advances to the commit that contains the generic
payload messages, identified both by commit and by the XML blob hash so the provenance is checkable.
Upstream no longer commits generated headers, so headers are produced on demand by one script from
the pinned XML and the generated output is not committed. The build's include path and source
includes move to the generated layout. The military dialect reaches the standard messages —
heartbeat, command, time synchronisation, file transfer, component metadata — through its generated
base-include chain, so nothing extra needs generating to use them.

**Payload configuration table.** Compile-time selection of one payload type per image. Each row
names: payload id, the Function list, and per Function its `function_type`, activation pattern,
capability flags, display labels and validity period; plus the payload's resource pool capacity,
burst size where relevant, and its fault-injection profile.

| Payload | Function | Type | Pattern | Flags | Pool |
| --- | --- | --- | --- | --- | --- |
| Firearm | semi-auto | cargo dispensing | multiple | arm, disarm, activate, deactivate, reset, self-test, resource | capacity = magazine |
| Firearm | full-auto | cargo dispensing | multiple | as above; one activation spends a burst of N | shared |
| Bomb | command detonate | vendor defined | single | arm, disarm, activate, deactivate, reset, self-test, resource | capacity = 1 |
| Bomb | proximity | vendor defined | single | as above, plus self-activating | shared |
| Dropper | release | cargo release | multiple | arm, disarm, activate, deactivate, reset, self-test, resource | capacity = items |

`PROTECTIVE` is not used for the bomb: the flag means the armed state protects the vehicle, and its
practical effect would be to cancel the stop semantics chosen for a disarm. The on-the-ground caution
behaviour wanted from it is already carried by the self-activating flag's own text.

**Modes are Functions.** A Mode has its own arming, its own activation, and its own state report.
Nothing fans out: an arm or disarm addressed to a Function changes only that Function, so a payload
can be armed in one Mode, in the other, or in both. Changing which Mode an operator input drives
sends no message at all, which is why a Mode change can never disarm anything. `ACTIVATE` requires
the addressed Function to be armed and otherwise is refused with a wrong-state result.

**Activation ladder.** Each Function reports its own position on the single activation-state ladder:
disarmed, arming, armed, activating, active, completed. There is no mirrored or payload-level
arming state; the dialect has no payload-level state message, and per-Function reporting was chosen
over mirroring because it is more expressive and avoids duplicated renewal traffic.

**Operation handling.** The accepted generic operations are the probe with no operation, arm, disarm,
activate, deactivate, reset and self-test; everything else is answered unsupported. Deactivate is not
optional decoration: the dialect requires a function that can report active, or whose discrete
activations can be stopped while they run, to advertise the deactivate capability, whatever started it, so
that a client can always make it safe or stop it from payload info alone. A repeated request under the
same requester, session and request key is answered as a duplicate, while an already-satisfied arm under
a fresh key is accepted. A stop arriving while the addressed Function is activating ends the operation as
preempted with its cause named; both deactivate and disarm act as that stop, deactivate leaving the
Function armed and disarm taking it to disarmed. Operation requests are answered with operation status,
never with a command acknowledgement. Both directions of the operation exchange are correlated on the keys
the protocol defines, and cancellation is accepted and answered.

**Resource pools.** A resource is a pool scoped to the payload and its instance epoch, identified by
resource id, not a per-Function quantity. One pool per payload; the pool report is emitted under
every Function that advertises the resource capability so a Function-scoped query always answers, and
a client deduplicates on resource id. Reports never file a pool under function id zero, because zero
means unknown in reports rather than payload-level. Exhaustion is reported as an exhausted state with
a zero remaining count, and only a changed replenishment epoch replenishes a spent unit — neither a
reset nor a state change does.

**Inhibition and the countdown.** The bomb reports two named inhibition records: the safe separation
timer and link loss. The safe separation timer carries a linked remaining-time measurement in seconds
with the remaining-until-clear role, which is the dialect's designed countdown affordance, and the
guard rail that a countdown reaching zero does not itself clear the inhibition is honoured. Because
measurement values are sent only on request or on schedule, the operator's live countdown requires
the client to install a stream rule. Advertising inhibition and measurement reverses the earlier
decision to leave both capabilities off, and it is the reason those capabilities appear at all in this
branch.

**Renewal duty.** A Function that is arming, armed, activating, active or deactivating renews its
state at no more than half the validity period it last reported, and a Function that has left those
conditions keeps renewing the new state for at least three validity periods. Renewals come from the
safety reserve and are independent of any stream rule the client installed. Unsolicited intervals
default to zero — startup, change and renewal only — with a per-type default field retained so a
default stream is a data change.

**Time.** Reports use the instance-monotonic time basis backed by the device uptime clock, and time
synchronisation messages are handled so a client can age reports without a real-time clock on the
device. The same monotonic clock backs the signing timestamp when signing is enabled.

**Epochs and restart.** The instance epoch is persisted so that every new value is greater than every
earlier one across restarts, and a power cycle counts as a restart. The device has no EEPROM and nothing
is persisted out of the box: what the board does offer is two megabytes of external quad-SPI NOR flash that
the firmware itself executes from, currently declared with no partitions at all, so reserving a partition
for it and enabling the settings backend on top of the flash map is a prerequisite of this behaviour rather
than something to discover late. The battery-backed register on the processor survives a warm reset but not
a power cycle, which makes it a cache rather than the answer. The manager epoch changes on every restart and
is reported in catalogue status. A restart may discard the client's stream rules, which the client reinstalls
when it notices the manager epoch change.

**Fault injection.** Faults are triggered from a seeded timer so runs are reproducible, and come in
two classes: a self-clearing fault that expires on a timer, and a fail-safe that holds until restart
and refuses operations. A fault is expressed across the state axes — health, availability, and an
inhibition record — and refused operations name an inhibited result. A reboot is a real device reboot
by default, which drops and restores the link, with a configuration option to restart only the
device-side instance so scripted runs keep their log and their rules.

**Commands.** The two mandatory commands are implemented with a rule table keyed by message id and
the full selector tuple, honouring wildcard selection, removal with minus one and default with zero.
Capacity budgeting, rule suspension and the associated status text are out of scope, so the manager
answers accepted rather than computing whether a schedule would overflow. Only the long command
carrier is accepted; the integer carrier is answered with the defined long-only result so a client
can retry once.

**Catalogue.** The payload catalogue, its component metadata exchange and the file transfer protocol
are deliberately out of this branch. Catalogue status is reported as unavailable with the manifest
digest unfilled, and the client follows the documented fallback of using `PAYLOAD_INFO`. The
catalogue mode remains a runtime switch so that adding file transfer later is additive rather than a
rewrite of the discovery path. The private function keys and inhibition record identifiers that would
otherwise live in a catalogue are named in the interface document instead. A profile operation
arriving without a catalogue is answered with the defined unsupported or mismatch result.

**Signing.** Signing exists behind a configuration switch that defaults to off, with the rule to drop
unsigned inbound frames tied to the same switch so it cannot strand the device. The dialect mandates
signing for the link but explicitly names a bench or simulation as a setup without authentication, which
is the basis for the deviation. Key distribution is out of scope; there is no well-known bench key and no
standard assignment mechanism. The freshness window is a trap worth naming in the contract: the library
compares a per-packet counter against a configured limit whose comment claims a minute while the arithmetic
only works out to a minute for one particular choice of tick, so the units the device feeds the signing
timestamp are a deliberate decision rather than a default. A device whose counter starts near zero against a
peer whose is wall-clock time is rejected outright, not merely judged stale.

**Board layer.** The Zephyr layer stays a thin shell: the serial device, the led, the reboot call,
settings storage and the periodic poll. It is not unit tested, as today. Only the Teensy 4.0 is a
functional target; the other boards must continue to compile and nothing more.

**Deliverables.** The firmware, an interface control document for the device, and a separate short
handoff note for the later client and drone-server efforts. The interface document carries: the pinned
dialect and its generation command; the configuration table above; the private function keys; the
inhibit record identifiers; the arm-delay setting table retained as device data; the wire surface
including what is deliberately not sent; the time and signing policy; the epoch persistence rule; and
every deliberate deviation from the dialect.

## Testing Decisions

- A good test asserts on what the Payload Manager emits and on the state a client would observe, never on internal fields. The seam is the payload manager core: configuration and an injected clock in, messages in, emitted messages out.
- One seam only. Both Mode state machines, the resource pool, the inhibition and its countdown measurement, the renewal timers, the operation record with its duplicate key, fault injection and the epoch bookkeeping all hide behind it and are exercised through it.
- Injecting the clock makes renewal, countdown, burst timing and the fault timer deterministic without a board, and makes an out-of-order or repeated input trivial to express.
- The board layer is not tested; its acceptance is a log of the bench link showing the expected message set, including the link dropping and returning across a reboot.
- The old ESAD-specific assertions move into the new suite as the bomb's safe-separation-timer cases rather than being repaired in place, because the ESAD messages leave the connector.
- Prior art is the existing host-compiled check-macro test harness for the ESAD state module: plain assertions on a pure module driven by explicit millisecond values, with no board runtime. The new suite keeps that style and extends it.
- The test binary gains a build target so it is compiled and run as part of the build rather than by an untracked hand command, which is what allowed the existing suite to drift unnoticed.
- Behaviour the suite must cover: enumeration of Functions with wildcard selectors; per-Function arming including arming one Mode and not the other; activation spending one round, a burst, and the store's single unit; refusal with a wrong-state result when activation is attempted unarmed; duplicate suppression on the correlation key; preemption when a disarm interrupts an activation; exhausted pool and completion reporting; the safe-separation countdown reaching zero without clearing the inhibition; renewal at half the validity period and the three-period tail after a change; stream rule installation, replacement, removal and default; unsupported and long-only command results; instance epoch ordering across a simulated restart; fail-safe refusing operations until restart.

## Out of Scope

- The payload catalogue itself: its JSON document, component metadata exchange and file transfer service. A read-only file transfer server remains the first item of the follow-on work.
- Typed profile operations beyond what the mode and operation model needs; capability profiles, profile actions and properties with structured input and output.
- Any client: the Python bench harness and the drone's payload-control server are later efforts. The dialect's Python bindings are not bundled by the installed client library, so the follow-on work needs generated dialect headers of its own.
- Ground-station interoperability with a real viewer, and any expectation about how a ground station renders a payload manager.
- Operator control arbitration, the control status message and the gateway trust list, all of which are accepted and ignored here.
- Events, current event sequence and event bindings.
- Multiple payloads presented by one image.
- Signing key provisioning, key exchange and the secure-payload deployment case.
- Full functionality for the other supported boards.
- A runtime-changeable payload type; only the catalogue mode is a runtime switch.

## Further Notes

- Three earlier decisions were deliberately reversed during the design interview and the spec carries the later answer: inhibition and measurement capabilities are on rather than off; arming is per Function rather than shared with a mirrored fan-out; and the bomb keeps two Mode Functions rather than collapsing to one.
- `PAYLOAD_ACTIVATION_PATTERN` has no private value range, unlike the measurement kind enum, so a vendor cannot invent a pattern — an unrecognised value must be treated as unknown. This is why the modes had to be expressed with the five standard patterns.
- The generic protocol's own text pins the safe-and-arm function type to single-use activation and ties its disarm path to the ESAD messages, which is why the bomb's Functions are typed as vendor defined rather than as the standard safe-and-arm type.
- The resource pool being payload-level rather than per-Function is the reason one magazine can serve two Modes without a client double-counting; the deduplication key is the resource id.
- A reboot drops the USB serial link and forces host re-enumeration. That is not noise in a log; it is the failure mode an integrator will meet first, which is why the real reboot is the default.
- Seven decisions are worth recording as architecture decision records when they can be written next to the spec they justify: the payload-owned manager with one component id per payload; the ESAD track below the connector; generating headers rather than vendoring them; Modes as Functions with per-Function arming; the catalogue being deliberately absent; signing off by default; and the bomb not being protective.
- The interface document is the contract that outlives this branch. The handoff note is the part expected to be discarded.
