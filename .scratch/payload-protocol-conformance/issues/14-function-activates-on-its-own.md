# 14: A Function activates on its own

Tracked on GitHub as stopgap944/teensy_mavlink#20, closed here as a mirror.


**What to build:** A Self-activating Function actually does it: while armed it acts without waiting for a
request, and the report says the Function itself was the cause. The capability is already advertised on one
Function of the bomb row, so today the simulator promises a thing it never demonstrates — and a Client
reading the flag has no way to check it is being told the truth.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (self-activation and the change source of
the most recent lifecycle change), § Report Renewal and Display (a Self-activating Function is kept current
in any state).

**Blocked by:** 05 (The state report says what changed the lifecycle), 06 (Activations take real time, and
the stages show it).

**Status:** done — implemented and merged in 35ffdb9; the bomb's `proximity` now acts on its own while
armed after its 5 s detection wait, spends a Unit, and reports itself as the cause

- [x] A Function marked Self-activating acts while armed with no request from any Client
      — test_self_activating_function.c::test_armed_function_acts_with_no_request_at_all; the act runs
      in pm_run_self_activations, lib/payload_manager/payload_manager.c:2578, in the tick after the
      ending runs, with no operation record because no key is outstanding.
- [x] The state change it causes reports a change source naming the Function itself, not the Client that armed it
      — test_the_act_does_not_blame_the_client_that_armed_it (FUNCTION with requester pair 0, through
      ticket 05's pm_note_change path).
- [x] The self-activation field says whether the Function may act without a further request in the state it is in
      — test_self_activation_field_follows_the_state: `self_activation` now reports the state
      (ENABLED only where an act can start), not the capability flag.
- [x] Its state is kept renewed while it is Self-activating, whether or not the Client installed a rule
      — test_self_activating_state_is_kept_current_with_no_rule and
      ::test_renewal_survives_a_rule_installed_and_removed (a SELF_ACTIVATING Function is kept current
      in any state, so the three-period tail no longer closes its duty).
- [x] Its own act consumes a Unit the same way a requested Activation does, and the resource report shows it
      — test_its_own_act_spends_a_unit_and_reports_the_pool (opens the Safe separation window too);
      ::test_the_act_moves_no_other_function_on_the_row keeps it to its own Function.
- [x] The Function that demonstrates it is recorded, and it is consistent with ADR-0004, which makes every Mode a Function with its own arming
      — ICD §3 Function rows, docs/interface-control-document.md:139 (bomb fn 2 `proximity`, the only
      Self-activating Function, :150) and the `self_activation_delay_usec` row of the device-waits
      table (:173, 5,000,000); proximity is a Function with its own arming exactly as
      docs/adr/0004-modes-are-functions-with-per-function-arming.md requires — the act starts from its
      own ARMED state, no Mode-level shortcut.
- [x] Capture: an unrequested state change on the wire, attributed to the Function
      — .scratch/payload-protocol-conformance/bench-capture-bomb-surface-runB2.log step 6b: fn 2 moves
      ARMED→ACTIVATING→COMPLETED with no operation request at all for 7 s, the moving frames carrying
      "chg=FUNCTION chg_req=(0,0)" (PASS "the unrequested change names the Function as its cause, not the
      client"), arriving 5.005 s from the arm report — PASS against the row's self_activation_delay_usec of
      5,000,000 — and the act spent the store with "PAYLOAD_RESOURCE fn=2 ... rem=0 cap=1 state=EXHAUSTED"
      beside it (PASS). The first attempt had this claim reading 3.003 s on a harness anchoring bug, not a slow device.

## Comments

- **Row change.** The bomb's `proximity` Function became genuinely self-activating: it already
  advertised SELF_ACTIVATING while never acting, and the ticket put the truth on the row —
  `self_activation_delay_usec` 5,000,000 (device truth, scaled by `bench_time_scale`), with
  `self_due_usec` anchored by pm_note_change so the board's poll rate cannot shift the act. The
  pre-pass capture confirms the old lie: armed, then silent for 6 s.
