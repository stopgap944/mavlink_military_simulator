# 06: Safe separation inhibit and its countdown

**What to build:** The window between activation and the moment arming becomes available again is reported
as a reason the payload is holding, with a live countdown the operator can watch. Arming before the window
closes is refused, and the refusal carries why.

**Blocked by:** 03 (Interval and request rule table), 05 (Activation and the shared resource pool).

**Status:** done — implemented and merged in 5a9c84f; safe separation and link-loss inhibit records, streamed countdown, and arming refused as inhibited

- [x] Two named inhibit records are reported: the safe separation timer and link loss.
- [x] The safe separation timer carries a linked remaining-time measurement in seconds with the
      remaining-until-clear role.
- [x] A measurement value is sent only on request or on schedule, so the live countdown requires the
      client to install a stream rule; the ticket proves the countdown streams once a rule exists.
- [x] An arming request refused during the window names an inhibited result rather than a bare
      unavailability.
- [x] A countdown reaching zero does not by itself clear the inhibition; only a current report showing
      clear does, so a stale or lost report cannot falsely signal readiness.
- [x] The inhibit records carry stable identifiers that the contract names, since the catalogue that would
      otherwise define them is absent.
- [x] The inhibition axis stays independent of availability, health and data quality: an inhibited payload
      still reports its own state on the other axes.
- [x] Link loss raises its own inhibit record and clears when the link returns.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on
by later tickets:

- **Inhibit-record currency is by change and by rule — both.** Renewal (07) covers a live Function's
  `PAYLOAD_STATE` only; inhibit records sit outside it. Opening and closing a record (window opens on an
  accepted `ACTIVATE`, closes on the first tick strictly later than its end; link loss raises and clears on
  the board's observation) emit a report of their own, like any state change. An installed
  `PAYLOAD_INHIBIT` rule keeps a raised record current at the Client's interval, each scheduled copy a
  fresh observation — that is how a lost change report is recovered. This is what the "only a current
  report showing CLEAR counts" rule rests on, and the choice was change-plus-rule deliberately.
- **Freshness is the Client's to compute, not the manager's secret.** Every inhibit and measurement report
  carries `observation_time_usec`, `time_basis` INSTANCE_MONOTONIC and `valid_for_msec`, so a Client ages a
  report from the wire alone: stale ACTIVE means hold, never readiness; readiness is a fresh report showing
  CLEAR. Proven through the seam by arithmetic on emitted fields, including the stale-and-hold case and
  rule-driven recovery.
- **Zero grants nothing.** The window closes on the first tick strictly later than its end, so at the end
  instant the countdown reads exactly 0.0 beside an ACTIVE record with the arm still refused. The refusal
  gate reads the record's state, not the raw clock: between the window's end and the closing tick an arm
  is refused exactly as the Client's last report says, and the CLEAR report and the flip happen together.
- **Identifiers, named in the header for the contract to copy** (the catalogue is absent):
  `PM_INHIBIT_ID_SAFE_SEPARATION_TIMER` = 1 with reason LOCKOUT(7),
  `PM_INHIBIT_ID_LINK_LOSS` = 2 with reason COMMUNICATION(5),
  `PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING` = 1, kind DURATION_REMAINING_S(12), role
  REMAINING_UNTIL_CLEAR(51). The countdown is linked (measurement_id/role filled) only while it exists;
  a CLEAR record and link loss carry measurement_id 0.
- **Payload-level records filed per advertising Function**, exactly as ticket 05 files the pool report:
  each record's report goes under every Function advertising the INHIBIT capability, copies share one
  `report_sequence` per emission event, and the Client deduplicates on (inhibit_id, report_sequence);
  measurement copies likewise under MEASUREMENT advertisers on (measurement_id, report_sequence).
  `PM_MAX_EMIT` rose 8 → 16 for the doubled copies. A record never raised is absent from pulls and rules.
- **Duration is device data in `pm_config.safe_separation_duration_usec`**: the bomb table carries
  30000000, the core holds no constant and never reads the legacy ESAD timeline module. Ticket 09 scales
  bench runs by scaling this field (or the table it comes from), not by new core logic. 0 opens no window.
- **Both bomb Functions now advertise INHIBIT(2) and MEASUREMENT(4)** — the spec's reversal of the earlier
  off decision. `PAYLOAD_INFO` capability flags are 511 and 1023; two exact-value assertions in
  `test_payload_manager.c` were updated as data, and one clock change in
  `test_activation_resource_pool.c` moves a re-arm past the window that predates this ticket.
- **The one-shot record selector is parameter 4** of `MAV_CMD_REQUEST_MESSAGE` (inhibit_id or
  measurement_id, 0 wildcard) — the interval command's parameter 5 shifted one place, per ticket 03's
  layout note. The contract must state it.
- **The refusal gate covers ARM only** and answers REJECTED + `PAYLOAD_OPERATION_RESULT_INHIBITED` with
  the active records co-issued under the requested Function — the ticket 05 co-issued-report shape.
  Other operations keep their existing results; ticket 09 extends refused-with-a-reason to faults.
- **Board obligation:** the board calls `payload_manager_report_link(pm, down, now_usec, out)` when the
  bench link drops or returns; nothing calls it on the device yet — wiring the trigger is ticket 09
  (faults) or 13 (bench acceptance). A repeat of the recorded state emits nothing. An instance-only
  restart resets both records to never-raised and zeroes the countdown sequence; the board re-observes
  the link.
