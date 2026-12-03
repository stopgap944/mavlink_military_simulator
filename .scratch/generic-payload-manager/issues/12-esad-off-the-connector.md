# 12: ESAD off the connector

**What to build:** Generic payload traffic is the only thing on the connector, so a log of that link is a
true record of what a drone would see. The ESAD-specific detail drops below the payload's own boundary and
becomes observable, if at all, on a debug link.

**Blocked by:** 05 (Activation and the shared resource pool), 06 (Safe separation inhibit and its
countdown).

**Status:** done — implemented and merged in 63eee45; only generic payload traffic on the connector, ESAD state module deleted, timing moved into the manager suite

- [x] No ESAD-specific message appears on the connector during a full arm, fire and countdown cycle.
- [x] The ESAD state module becomes device behaviour below the payload manager, observable on a debug link
      at most and removable without touching the contract.
- [x] The board layer neither assembles nor decodes ESAD-specific frames on the connector.
- [x] The assertions that proved the safe separation timing now live in the payload manager suite as the
      bomb's countdown cases.
- [x] The superseded test file is gone rather than left compiling against behaviour no longer on the wire.
- [x] The contract records this as a deliberate deviation, with the reason: the drone speaks one uniform
      protocol to any payload, while the arming hardware below keeps a comms spec its manufacturers will
      not replace.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on
by later tickets:

- **The deviation, worded for the contract:** this device puts no ESAD-specific message on the bench link at
  all, and sends no status frame of its own alongside the generic ones. The reason is deliberate: the drone
  speaks one uniform protocol to any payload, while the arming hardware below the payload's own boundary
  keeps a comms spec its manufacturers will not replace. A capture of the connector is therefore a true
  record of what a drone would see. The ESAD detail is device behaviour below the payload boundary,
  observable on a debug link at most; this board has one UART and routes nothing to a debug link, so the
  ESAD messages are absent from the wire rather than relocated to a second one.
- **The ESAD state module is dropped, not demoted.** Once `ESAD_ARMING` left the connector nothing drove it:
  the generic operation model is what arms and fires the store. Its arm-delay countdown is the safe
  separation inhibit record plus its linked remaining-time measurement (ticket 06), its thirty seconds is
  device data in `pm_config.safe_separation_duration_usec` rather than a timeline constant, and its
  arming/ignition/pin fields are the activation ladder. No code path left behind pretends it is on the
  connector: `src/esad_state.c`, `src/esad_state.h` and the `esad_state` test target are deleted, so the
  contract is untouched by whether the module ever comes back.
- **The local request extension goes away, because the generic model already says it.**
  `ESAD_LOCAL_REQUEST_EXECUTE` (2) was never part of the upstream `MAVLINK_M_ESAD_ARMING_REQUEST` enum,
  which defines only DISARM and ARM: it was this project's invented third value for "fire, as distinct from
  arm". Its equivalent in the generic operation model is `PAYLOAD_OPERATION_ACTIVATE` — an Activation being
  exactly the discrete action that spends the store, and the glossary's term that avoids "fire" — which
  ticket 05 already implements and the activation suite already covers. So the extension is deleted rather
  than translated, and nothing on the generic side needs a new operation.
- **The arm-delay setting table becomes the duration table.** `ESAD_SIM_ARM_DELAY_SETTING` (=3) existed only
  to fill `ESAD_STATE.arm_delay_setting`, so it left with the module. When ticket 14 carries "the arm-delay
  setting table retained as device data" into the contract, the device data is
  `pm_config.safe_separation_duration_usec` per payload type — the bomb's 30 s lives in the payload table —
  not an ESAD setting code.
- **Board obligation, revised:** the board transmits the core's emit set and nothing else. It has one
  `uart_poll_out` path, inside `transmit_emit`, and calls no `mavlink_msg_*_pack` and no
  `mavlink_msg_*_decode` of its own, so no frame of any kind reaches the connector without passing through
  the seam. The led is indication, not protocol: it mirrors activation state the way `HEARTBEAT.custom_mode`
  does, taking the most advanced Function — lit while a Function is armed, blinking once an Activation has
  run, out while every Function is disarmed.
- **Proved at the seam, not by grep:** `test_full_cycle_carries_no_esad_traffic` logs the emit set of a full
  arm, fire and countdown cycle, asserts `ESAD_STATE` and `ESAD_ARMING` are absent from it, and asserts every
  logged message id is one of the ten generic ids this manager can emit. Because the board adds no traffic of
  its own, that emit log is the connector.
- **The timing coverage moved before the old file went.** Handed over into
  `test_safe_separation_inhibit.c` as the bomb's countdown cases, on the legacy timeline's own numbers so the
  handover is checkable case by case: quiet before the store separates (`test_tick_before_pin_pull_no_change`),
  the countdown starting at the whole thirty-second window at the Activation
  (`test_tick_at_pin_pull_starts_countdown`), reading half the window half way (`test_tick_mid_countdown`),
  still holding a full second and refusing an arm one second before the window opens
  (`test_tick_window_not_yet_open_at_39999ms`),   reading zero at the end instant beside a still-ACTIVE record
  with the arm still refused (`test_tick_window_opens_at_40s`), and spent and silent after the close with the
  arm accepted (`test_tick_stays_at_zero_after_window`, `test_arm_after_window_succeeds_and_closes_ignition`).
  What the old suite proved as a device fault on an early arm is reported generically now — a refusal with
  the inhibited result beside the active record — so no fault-latching case was carried over; ticket 09 owns
  faults.
- **Untouched on purpose:** `src/payload_manager.c` is byte-for-byte what ticket 06 left, and
  `PM_MAX_EMIT` is unchanged. The only core change is the header note on `payload_manager_handle_message`,
  which used to say the board still consumed the ESAD frames; it does not.
  `test_unrelated_message_is_ignored` still packs an `ESAD_ARMING` inbound, deliberately: it now proves the
  core ignores a legacy frame a client puts on the connector rather than consuming it.
