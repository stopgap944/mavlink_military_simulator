# 02: Payload manager seam and the enumeration tracer

**What to build:** Over the bench link, a client asks a simulated bomb payload what it offers and gets a
complete answer: every Function it has, what each one is, what it accepts, and a fresh state report on
request. This stands up the single seam everything else is tested through — a payload manager core with
configuration and an injected clock going in, inbound messages coming in, and outbound messages coming
out — and reduces the board layer to serial, led, periodic poll, reboot and storage.

**Blocked by:** 01 (Reproducible dialect, build green again).

**Status:** done — implemented and merged in e0b5120; no commit in main..HEAD mentions ticket/02, so the
hash is the ticket/02-payload-manager-seam branch tip, verified an ancestor of HEAD

- [x] The payload manager core owns all protocol behaviour; the board layer assembles and transmits
      frames but decides nothing — src/main.c keeps only uart, led, periodic poll, reboot and storage:
      every inbound frame goes raw to payload_manager_handle_message (src/main.c:263) and transmit_emit
      (src/main.c:69) only serialises the core's emit set; the bomb capture saw only the core's intended
      kinds on the connector.
- [x] A host-compiled check-macro test suite for the core runs as part of the build, in the style of the
      existing state-module tests, with the clock supplied by the test — tests/test_payload_manager.c
      runs as ctest target payload_manager under make test, on the CHECK-macro pattern of the
      state-module suite tests/test_esad_state.c, with the clock injected per call as
      payload_manager_tick(&pm, 1000000, &out).
- [x] The payload config table exists and is populated for one type: the bomb, presenting two
      vendor-defined Functions — command-detonate and proximity — each single-use, each advertising arm,
      disarm, activate, deactivate, reset, self-test and resource, with display labels, a validity period
      and a one-unit resource pool — pm_config_bomb (src/payload_manager.c:8), valid_for_msec 1000 and
      resource_capacity 1, proven by test_wildcard_payload_info_returns_one_record_per_function and on
      the wire as `PAYLOAD_INFO pl=11 fn=1 type=65534 caps=511 pat=15 flabel='command-detonate'`; note
      the mask's inhibit and measurement bits and the firearm and dropper rows came from later tickets.
- [x] Any Function that can report active, or whose discrete activation can be stopped while it runs,
      advertises the deactivate capability, which the dialect requires so a client can always make it safe
      or stop it from payload info alone — test_every_function_advertises_deactivate checks the DEACTIVATE
      bit on both bomb Functions; ICD §3 records the dialect requirement.
- [x] A wildcard payload info request returns one info record per Function, each carrying numeric
      identity, function type, activation pattern, capability flags and display label —
      test_wildcard_payload_info_returns_one_record_per_function (ids 1 and 2, VENDOR_DEFINED, SINGLE,
      caps 511 and 1023, labels); on the wire: `PAYLOAD_INFO pl=11 fn=2 type=65534 caps=1023 pat=15
      ep=1 plabel='bomb' flabel='proximity'`.
- [x] A request naming a specific Function returns that record; a selector naming no Function this
      payload has returns nothing rather than a fabricated record —
      test_specific_function_selector_returns_that_record and
      test_selector_naming_nothing_returns_no_record: function 99 and payload 12 return no record.
- [x] Catalogue status reports the expected payload and Function counts, catalogue state unavailable, and
      an unfilled manifest digest — test_catalogue_status_counts_state_and_digest (counts 1 and 2,
      UNAVAILABLE, digest all zero); on the wire: `PAYLOAD_CATALOGUE_STATUS mepoch=1 pc=1 fc=2 seq=1
      state=UNAVAILABLE digest0=allzero`.
- [x] A request-message command for a specific report returns exactly one fresh copy of it —
      test_request_state_returns_one_fresh_copy (one PAYLOAD_STATE, seq 1) and
      test_repeated_state_request_is_fresher (second request answers seq 2 at the newer clock); the bomb
      capture notes "returned exactly one fresh PAYLOAD_STATE".
- [x] Heartbeat keeps its generic type, invalid autopilot and active state, with custom mode mirroring
      activation state as a convenience for a generic ground station —
      test_heartbeat_keeps_generic_identity (MAV_TYPE_GENERIC, MAV_AUTOPILOT_INVALID, MAV_STATE_ACTIVE)
      and test_heartbeat_custom_mode_mirrors_activation_state; on the wire: `HEARTBEAT type=0 ap=8
      base=0 custom=DISARMED status=4`.
- [x] Reports carry the instance-monotonic time basis, and time synchronisation traffic is handled so a
      client can compute report ages without a real-time clock on the device —
      test_payload_info_carries_identity_time_basis_and_labels (time_basis INSTANCE_MONOTONIC),
      test_timesync_request_is_answered_on_the_report_clock and test_timesync_response_is_not_answered;
      capture B: `TIMESYNC tc1=4660 ts1=1784683000000`, the device clock in ns on the report clock.
- [x] The ESAD-specific messages remain on the connector in this ticket; they are retired later, once the
      generic path proves the behaviour they used to show — satisfied with a note: they did remain at
      this ticket's tip (send_esad_state in main.c at e0b5120), and the retirement anticipated here
      landed in ticket 12 (merge 63eee45, "ESAD-specific traffic off the connector, legacy state module
      deleted"); the bomb capture verifies `ESAD_STATE` 53030, `ESAD_ARMING` 53031, `ESAD_CONFIG` 53032
      as seen: no.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on
by later tickets:

- **Selector convention.** On a request-message command, parameter 2 selects the payload and parameter 3
  selects the Function, with zero meaning wildcard. The interval rule table (ticket 03) must use the same
  convention, and the contract must state it, since the dialect fixes the field order but not this reading.
- **Heartbeat mirror rule.** Where the two Functions differ, the custom mode reports the most advanced
  activation state across them. Convenience only, never an authority.
- **Time synchronisation.** Answered only for an initial request, with the reply carrying the device clock
  in nanoseconds on the report clock; acknowledgements report progress as complete.
- **Epochs are stubbed** at one value in the core until the restart ticket replaces the stub with persisted
  state.
