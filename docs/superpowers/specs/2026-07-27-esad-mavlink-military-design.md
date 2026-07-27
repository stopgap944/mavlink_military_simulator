# ESAD MAVLink-M Bench Harness — Design

Date: 2026-07-27
Status: Approved for planning

## Purpose

This project previously used `c_library_v2` for MAVLink parsing on a Teensy 4.0
running Zephyr, receiving RC channel data over USB CDC-ACM and printing a
placeholder plaintext payload-arm state. The `lib` submodule has since been
swapped to `mavlink-military` (the Dronecode MAVLink-M dialect), and the goal
is now to replace that placeholder with a real implementation: the device
intakes `ESAD_ARMING` messages and produces `ESAD_STATE` messages, simulating
one Electronic Safe and Arm Device (ESAD) instance.

This is a **bench/development harness**: it simulates an ESAD's internal
state in software so a ground-control-station or gateway implementation can
be exercised during development. There is no real arming hardware (no GPIOs,
no physical pull-pin, no ignition circuit) involved — every field described
below is a software simulation.

## Scope

**In scope:**
- Parse `ESAD_ARMING` (msgid 53031) from the incoming MAVLink-M byte stream
  over USB CDC-ACM, replacing the current `RC_CHANNELS` handling entirely.
- Emit `ESAD_STATE` (msgid 53030), both on a 1 Hz heartbeat and immediately
  after any state change.
- One simulated ESAD instance with fixed addressing (`esad_id = 1`,
  `store_id = 1`).
- A boot-timed safety timeline (pin-pull, safe-separation countdown) gating
  when arm/execute requests are honored, and a fault latch for premature
  requests.
- A project-local `EXECUTE` request value, documented as a deviation from
  the upstream dialect (see "Local extension" below).

**Explicitly out of scope for this iteration:**
- `ESAD_CONFIG` (53032) handling — no live `trigger_distance_mode`
  reconfiguration. `ESAD_STATE.trigger_distance_mode` reports a fixed
  constant.
- Any other MAVLink-M message (`STORE_STATUS`, `RWS_*`, targeting/tasking
  messages, etc.).
- Multiple ESAD/store instances.
- Any real GPIO/hardware I/O.
- A software/soft-reset path to clear a latched fault — only a physical
  power cycle clears it.
- Validation of `arming_challenge_hash` — the field is carried on the wire
  for shape-realism but not checked. Any `ESAD_ARMING` request is accepted
  or rejected based only on its `arming_request`/`esad_id`/`store_id`
  fields and the timeline/fault state below.

## Local extension: EXECUTE

The upstream `mavlink-military` dialect's `MAVLINK_M_ESAD_ARMING_REQUEST`
enum defines only two values: `0 = DISARM`, `1 = ARM`. This project adds a
third, **project-local** value, `2 = EXECUTE`, representing a fire/actuate
command distinct from arming.

This is a deliberate deviation from upstream's design convention, which
otherwise keeps "arm" and "act/execute" separable by message ID alone
(e.g. `FIRES`, `LOITER_MUNITION_CONTROL` carry kinetic-execution semantics
separately from `ESAD_ARMING`). That tradeoff was discussed and accepted
for this project.

Implementation: the MAVLink decode step does not validate against the
enum — `mavlink_msg_esad_arming_decode()` copies the raw `uint8_t` wire
value into the struct regardless of what values the enum defines. So
handling `EXECUTE` requires **no changes to the library or the `lib`
submodule** — only application code checking for the value:

```c
#define ESAD_LOCAL_REQUEST_EXECUTE 2  /* local deviation from upstream
                                         MAVLINK_M_ESAD_ARMING_REQUEST */
```

The submodule and generated headers are left untouched.

## State machine

### Timeline

Clock starts when the RX thread begins running (effectively, at boot /
first USB read):

| Time | Event |
| --- | --- |
| `t = 0` | Boot. `pin_state = PIN_PRESENT`, `arm_delay_remaining_s = -1` (not counting), `arming_status = DISARMED`. |
| `t = 10s` | Simulated pin-pull. `pin_state → PIN_REMOVED`. `arm_delay_remaining_s` starts counting down from 30. |
| `t = 10s .. 40s` | `arm_delay_remaining_s` ticks 30 → 0. |
| `t = 40s` | `arm_delay_remaining_s = 0`. This is the **window of acceptance**: ARM/EXECUTE requests are now honored normally. |

The clock is derived from `k_uptime_get()`, not a loop-iteration counter, so
it does not drift with variable thread wake timing.

### Incoming `ESAD_ARMING.arming_request` handling

- **`0 = DISARM`**: always honored, at any time, regardless of window or
  fault state. `arming_status → DISARMED`. (Does not clear a latched
  fault — see below.)
- **`1 = ARM`**: honored only if the window of acceptance is open
  (`pin_state == PIN_REMOVED && arm_delay_remaining_s == 0`) and the device
  is not already faulted. `arming_status → ARMED`. If received before the
  window opens, the device **latches a permanent fault** instead (see
  "Fault latch").
- **`2 = EXECUTE`** (local extension): same acceptance-window gating as
  ARM — received before the window opens, it duds the device exactly like
  a premature ARM. Within the window: if `arming_status == ARMED` at that
  moment, `ignition_status: CLOSED → FIRED` (one-way, terminal transition).
  If received within the window but the device is not currently armed
  (`arming_status == DISARMED`), it is a no-op — no fault, no ignition
  transition.

### Fault latch

On a premature ARM or EXECUTE (received before `t = 40s`):
`arming_status → MAVLINK_M_ESAD_ARMING_FAULT`, permanently. There is no
message-level recovery — only a physical power cycle (device reboot)
clears it. While faulted:
- Further ARM/EXECUTE/DISARM requests are ignored; `arming_status` stays
  `FAULT`.
- `ESAD_STATE` continues to broadcast normally, always reporting `FAULT`.

None of the three defined `MAVLINK_M_ESAD_FAULT_FLAGS` bits (`WIRING`,
`POWER_GLITCH`, `SIGNAL_INTEGRITY`) accurately describe "premature arm
attempt," so `fault_flags` is **not** set to any of them for this
condition — it stays `0`. The fault is fully represented by
`arming_status = FAULT`.

### Addendum: full `ignition_status` transitions

The original design left `ignition_status`'s path to `CLOSED` (a
prerequisite for the `CLOSED → FIRED` transition on EXECUTE) unstated.
Resolved during implementation planning, since it's a real behavior
decision:

- Starts at `OPEN` (device boot).
- A successful `ARM` (window open, not faulted) transitions
  `OPEN → CLOSED`.
- A `DISARM` while `ignition_status == CLOSED` reopens it,
  `CLOSED → OPEN`. `FIRED` is terminal — `DISARM` does not change it once
  fired.
- The fault latch (premature ARM/EXECUTE) does not change
  `ignition_status` — the fault occurs before any legitimate ARM ever
  closed the circuit, so it's left wherever it was (`OPEN`, in every
  reachable case, since faulting requires the window to not yet be open).

### Fields held constant (no dynamic behavior)

| Field | Value |
| --- | --- |
| `munition_status` | `READY` |
| `fault_flags` | `0` (always, including while faulted — see above) |
| `trigger_distance_mode` | `MANUAL` |
| `munition_type` | `0` |
| `track_uid` | all-zero |
| `arming_challenge_hash` | `0` (fixed; unvalidated on input) |
| `esad_id` | `1` |
| `store_id` | `1` |
| `arm_delay_setting` | `30S` (matches the simulated 30-second SST countdown) |
| `input_1` / `input_2` | `0.0` (implementation-defined, unused) |
| `sw_version_hash` | all-zero (unused) |

## Architecture

### Threading

The existing `mav_thread` (in `src/main.c`) changes its
`k_fifo_get(&rx_fifo, K_FOREVER)` call to a bounded timeout (100ms). On
each wake, in order:

1. Drain any queued `rx_block`s through `mavlink_parse_char`, dispatching
   `ESAD_ARMING` (msgid 53031) to the state-machine handler described
   above.
2. Advance the timeline clock (pin-pull at 10s, delay countdown 10s–40s)
   based on `k_uptime_get()`.
3. Send `ESAD_STATE` if either: ≥1 second has elapsed since the last send
   (heartbeat), or a message just handled in step 1 changed any field
   (immediate send).

This is a single thread, single state struct — no mutex, no second thread.
It matches the existing code's structure (one UART ISR feeding one
processing thread via `k_fifo`) and avoids introducing concurrency that
this bench harness doesn't need.

### TX path

No transmit path exists today — the current code only ever writes
plaintext status via `uart_poll_out`. Add:

1. `mavlink_msg_esad_state_pack()` (or `_pack_chan`) to build a
   `mavlink_message_t`.
2. `mavlink_msg_to_send_buffer()` to serialize it into a byte buffer.
3. `uart_poll_out()` per byte over the existing `mav_uart` CDC-ACM device
   — same output mechanism the current code already uses, just carrying
   binary MAVLink bytes instead of a text string.

### Build/config fixes

Currently broken regardless of this feature (the `lib` submodule was
swapped from `c_library_v2` to `mavlink-military`, but the build wasn't
updated):

- `CMakeLists.txt` line 5 points at the removed `lib/c_library_v2` include
  directory — change to `lib/generated/include`.
- `src/main.c`'s `#include <common/mavlink.h>` changes to the military
  dialect's generated umbrella header (exact include path — e.g.
  `<mavlink/v2.0/military/mavlink.h>` — to be confirmed against the actual
  generated file layout during implementation).
- `MAVLINK_COMM_0` channel usage is unchanged.

## Testing

Verification will exercise the state machine directly against the timeline
described above (e.g. sending `ESAD_ARMING(ARM)` before and after
`t = 40s` and confirming `ESAD_STATE.arming_status` matches the expected
`DISARMED` / `ARMED` / `FAULT` outcome), and confirm `ESAD_STATE` is
observed both on the 1 Hz heartbeat and immediately after a state-changing
request. Concrete test mechanics (host-side harness vs. on-device) are a
question for the implementation plan, not this design.
