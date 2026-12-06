# 09: A continuous Function runs and stops

Tracked on GitHub as stopgap944/teensy_mavlink#15, closed here as a mirror.


**What to build:** A Function that operates continuously can be simulated at all: it completes the start
request once operation has begun, reports that it is running, and completes the stop request once it has
stopped. The dialect names this pattern and the pattern table describes it, but no row uses it, so the
running state and the stop exchange are never exercised.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (activation-pattern table, the continuous
row).

**Blocked by:** 06 (Activations take real time, and the stages show it).

**Status:** done — implemented and merged in baf4894 (the row in cc4edc1, the stop timings in dd73d52);
the dropper's marker-light carries CONTINUOUS, starts on its own latency, holds ACTIVE renewed, and
stops on `stop_duration_usec` to ARMED or INACTIVE

- [x] A Function configured with the continuous pattern completes the start request once operation has begun and reports the running state
      — test_continuous_operation.c::test_the_dropper_row_carries_the_continuous_pattern and
      ::test_activate_completes_once_operation_has_started (COMPLETED + SUCCESS and ACTIVE at the end
      of the row's start interval, not before).
- [x] The stop request completes once operation has stopped, and the Function then reports armed if it stays armed and the inactive state otherwise
      — test_deactivate_completes_once_operation_has_stopped (EXECUTING + DEACTIVATING, completing on
      the first tick strictly later than the row's `stop_duration_usec`, back to ARMED) and
      ::test_a_function_that_cannot_be_armed_rests_inactive; a stop inside the start latency pre-empts
      the pending start (::test_stop_during_the_start_latency_preempts_the_pending_start).
- [x] A continuously operating Function reports no resource and does not draw on the shared pool
      — test_continuous_operation_reports_no_resource_and_draws_no_unit (no report on arming, start,
      stop or a pull aimed at it; a spent pool that refuses a discrete Activation still admits it).
- [x] A second start request while already running does not begin a second run
      — test_second_activate_while_running_begins_no_second_run, with
      ::test_activate_while_the_start_is_in_progress_is_refused and ::test_the_run_does_not_end_by_itself.
- [x] The running state is kept renewed for as long as it lasts, whether or not the Client installed a rule
      — test_active_state_is_renewed_without_a_rule and
      ::test_active_renewal_survives_a_stream_rule_on_the_same_report (one copy where they collide).
- [x] Which row carries the continuous pattern is recorded in the interface control document
      — ICD §3 Function rows, docs/interface-control-document.md:141: Dropper function 2 `marker-light`,
      `ILLUMINATION`, pattern `CONTINUOUS`, caps 412 with no `RESOURCE`.
- [x] Capture: the running state held for a measured interval, then the post-stop state after the stop request
      — .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log steps 5c-5f: fn 2 reaches ACTIVE at
      [37.057] at the end of the measured 2.002 s start; step 5d holds it 3 s with no request at all (PASS "ACTIVE
      persisted across the window (renewal duty, nothing else) -> ['ACTIVE']"); step 5e's DEACTIVATE answers
      EXECUTING/UNKNOWN "not completed on arrival" with DEACTIVATING on the wire; step 5f completes it 1.502 s
      after EXECUTING (PASS against the row's stop_duration_usec) and the Function lands ARMED — "the stopped
      light landed ARMED (it stays armed)".

## Comments

- **Row change.** The dropper row gained a Function: fn 2 `marker-light`, CONTINUOUS, armable in its
  own right per ADR-0004, advertising no `RESOURCE` capability because a finite Unit pool does not
  describe continuous operation.
- **Latitude taken, not on the spec's latitude list** (now ICD §3): the `stop_duration_usec` device-wait
  knob, marker-light 1,500,000 µs — without a wait of its own, "has stopped" would be the instant of
  the request and the DEACTIVATING answer could not be demonstrated anywhere. The `CONTINUOUS` reading
  of `activation_duration_usec` as start latency (not run length) is likewise the row's own.
- test_the_intervals_read_the_numbers_on_their_own_row keeps both intervals as row data (changing the
  numbers moves the expectations), and test_every_stage_and_result_pair_is_one_the_dialect_allows pins
  the whole exchange.
