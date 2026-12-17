# Simulated Payload (MAVLink-M)

A bench device that speaks the MAVLink-M generic payload protocol over one link — USB CDC,
UART, or Ethernet, chosen at build time — presenting a simulated ESAD store to a control server.
Where a term here conflicts with MAVLink-Military spec vocabulary, the spec is the authority;
the firmware depends on the spec, not the other way around.

## Language

**Payload Manager**:
The MAVLink component that presents payloads, owns their `payload_id` and `function_id` values,
answers queries and processes operation requests. This device is its own Payload Manager.
_Avoid_: the payload (when meaning the manager), server, node

**Payload**:
One item of equipment, identified by a `payload_id` plus its current `instance_epoch`.
_Avoid_: device, unit, asset

**Function**:
One capability of a payload, identified by `function_id` within that payload; `function_type`
gives it a shared meaning.
_Avoid_: feature, service, mode

**Client**:
The component that discovers functions, requests reports and sends operation requests to the
Payload Manager. Here: the payload-control server on the drone.
_Avoid_: ground station, host, peer, GCS

**Executing Component**:
A component that carries out a Function the Payload Manager presents. This device is both manager
and executing component, so it never addresses one.
_Avoid_: backend, driver

**Gateway**:
A component that forwards payload reports and requests across links while preserving the owning
Payload Manager's identity. Not used on the bench.
_Avoid_: bridge, router, repeater

**ESAD**:
Electronic Safe and Arm Device — the store being simulated. Its generic function type is
`ELECTRONIC_SAFE_AND_ARM`.
_Avoid_: squib, initiator, fuze

**Store**:
The item an ESAD arms and fires; a single-use thing whose one usable unit is spent when it fires.
_Avoid_: round, munition, round-of-ammunition

**Unit**:
One usable quantity of a Payload's shared resource, counted by `PAYLOAD_RESOURCE` and spent by an
Activation. The generic core counts units in one pool; a device table may name them for its device
— the firearm's units are rounds.
_Avoid_: item, charge, count (bare), round (outside the firearm table and its tests)

**Magazine**:
The firearm Payload's resource pool as its device knows it: one loaded container the semi-auto and
full-auto Modes draw on together, restocked by Replenishment. A device metaphor the generic core
keeps to the firearm table and its comments; the core itself holds units.
_Avoid_: clip, drum, ammo

**Instance** (`instance_epoch`):
One continuous period of a Payload reporting. The epoch rises when the payload is replaced or its
reporting process restarts; a lower nonzero epoch is always an older instance.
_Avoid_: incarnation, generation, boot

**Manager epoch** (`manager_epoch`):
The identity of the running Payload Manager, reported in `PAYLOAD_CATALOGUE_STATUS`. It moves on
a device restart and not on an instance-only restart, so a Client reinstalls its stream rules when
it sees it move.
_Avoid_: boot id, uptime, session id

**Bench link**:
The one direct link between this Payload Manager and one Client — USB CDC, UART, or Ethernet,
chosen at build time (ADR-0008) — with no router or Gateway in between.
_Avoid_: serial link, console

**Host-side**:
The label on every timing number the Bench Client prints or records — `clock` values, fields
like `command_to_ack_host_usec`, the `ms host-side` figures on its lines: timed on the clock of
the machine running the Client, never on the device's own clock. The machine is the host in this
label; the component on it is the Client.
_Avoid_: client-side, device clock (for these numbers)

**Activation**:
One discrete action of a Function, requested with `ACTIVATE`. On a single-use or multiple-use
Function it is the activation, not the arming, that spends a unit.
_Avoid_: fire, shot, discharge, trigger

**Replenishment**:
A restock that makes a spent unit usable again, shown only by a `PAYLOAD_RESOURCE` report carrying
a changed `replenishment_epoch`. Resetting and state changes are not replenishment.
_Avoid_: reload, recharge, reset

**Private function**:
A Function the dialect cannot name, reported as `VENDOR_DEFINED` and identified by a reverse-domain
key that exists only in the payload catalogue or a private ICD.
_Avoid_: custom type, vendor type, extension type

**Display label**:
Optional human-readable text on a Payload or Function. Never used for correlation, which is always
numeric.
_Avoid_: name, ID, key

**Mode**:
A Function of a Payload with its own arming and its own activation. Changing which mode an operator
input drives sends nothing to the payload; arming and disarming are separate acts on a specific mode.
_Avoid_: setting, profile option, submode

**Inhibit record**:
One named reason a Payload is holding, reported with its own `inhibit_id` and reason, on an axis
independent of activation state, availability, health and data quality. This device names three:
the Safe separation timer, link loss, and — bench persona only (ADR-0009) — the injected fault.
_Avoid_: interlock, block, inhibition (that word names the axis, not the record)

**Safe separation timer**:
The window after a store is separated during which arming is not yet permitted. Reported as an
inhibition plus a countdown measurement, not as a lifecycle state.
_Avoid_: arm delay setting, SST state, warm-up

**Self-activating**:
A Function that may act without a further request while armed, such as a proximity store that
detonates on its own. Reported per state; a client treats it as a caution while the vehicle is on the
ground.
_Avoid_: automatic, autonomous, hands-free

**Fail-safe**:
A device state reached by the payload's own checks that holds until the payload restarts, refusing
operations rather than reporting a lifecycle state of its own.
_Avoid_: error mode, locked out

**Stream rule**:
A periodic report a Client installs with `MAV_CMD_SET_MESSAGE_INTERVAL`, keyed by message id with
the full selector tuple. Minus one removes the identical rule; zero restores the payload type's own
default for that report.
_Avoid_: subscription, stream (bare), timer

**Renewal duty**:
The Payload Manager re-reporting a live Function's state at no more than half the validity period it
last reported, and a changed state for three validity periods more, so a Client never shows a stale
state; and re-reporting every raised Inhibit record in the same way, so a Client never reads silence
as that inhibition being clear. It comes from the safety reserve and is independent of any Stream
rule the Client installed.
_Avoid_: heartbeat, keep-alive, polling

**Flow step**:
One named stage of the Client ↔ Payload Manager communication flow in the docs' communication-flow
page, realized by zero or more message exchanges; documentation vocabulary, not protocol vocabulary.
_Avoid_: event, transaction (for this concept)
