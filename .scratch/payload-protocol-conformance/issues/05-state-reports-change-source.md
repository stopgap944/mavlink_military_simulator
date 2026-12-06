# 05: The state report says what changed the lifecycle

Tracked on GitHub as stopgap944/teensy_mavlink#11, closed here as a mirror.


**What to build:** Every `PAYLOAD_STATE` says what moved the Function into the state it is reporting, and
who, when a request did it. Today the field that carries the cause is never set, so a Client cannot tell
its own arming from another Client's, from the Payload's own act, or from manager policy.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (`PAYLOAD_STATE` carries the change
source and the requester of the most recent lifecycle change).

**Blocked by:** None (can start immediately).

**Status:** done — implemented and merged in 74d783b; change_source and the requester pair name the
most recent lifecycle change at every transition site, through change reports, renewals and pulls

- [x] A lifecycle change caused by a request reports a change source of REQUEST together with that request's requester system and component ids
      — test_state_change_source.c::test_arming_request_names_request_and_its_requester and
      ::test_disarming_request_names_its_own_requester.
- [x] A change caused by the manager itself reports the matching source and does not carry a stale requester identity
      — test_replenishment_lift_names_policy_with_no_requester and
      ::test_instance_restart_names_policy_with_no_requester (POLICY with the requester pair 0).
- [x] The fields name the most recent lifecycle change, not the first one since startup
      — test_boot_state_names_no_cause, ::test_activation_completion_keeps_the_request_that_granted_it
      and ::test_request_that_changes_no_state_keeps_the_earlier_cause; the cause is written per
      Function at every transition through pm_note_change, lib/payload_manager/payload_manager.c:799.
- [x] A state report produced by the Renewal duty repeats the cause of the change it is repeating, not a fresh one
      — test_renewal_repeats_the_cause_of_the_state_it_renews.
- [x] An arming caused by one Client and an Activation caused by another are distinguishable on the wire
      — test_arm_and_activation_from_two_clients_are_distinguishable; a fault keeps the last
      lifecycle cause instead of inventing one (test_fault_report_keeps_the_last_lifecycle_cause).
- [x] Capture: a state report after an arming carries the requesting Client's ids
      — .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log step 2b: the PAYLOAD_STATE issued
      beside the accepted ARM reads "fn=3 ep=2 seq=1 act=ARMED ... chg=REQUEST chg_req=(1,0)" — the bench Client's
      own system/component pair, and the same pair rides every client-caused report in all three logs. The
      contrast is on the wire too: the self-activation's reports name "chg=FUNCTION chg_req=(0,0)"
      (bench-capture-bomb-surface-runB2.log step 6b), not a stale requester.

## Comments

- Only the dialect's defined sources are used (UNKNOWN 0, BOUND_SERVICE 51, REQUEST 15, FUNCTION 60,
  EXTERNAL_INPUT 85, POLICY 90); FUNCTION is the source the self-activating Function of ticket 14
  needed, and a stop names its own stopper (test_stop_names_its_stopper_and_preemption_still_reads).
