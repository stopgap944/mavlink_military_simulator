# 07: A fault can end an Activation

Tracked on GitHub as stopgap944/teensy_mavlink#13, closed here as a mirror.


**What to build:** An Activation that is running when the payload's own checks find a fault ends as a
failure rather than finishing successfully, which is the only way a failed Activation can be told apart
from a successful one. Before this ticket a fault could only refuse operations that had not started.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations ("One that a fault ends reports FAILED
with FAULT").

**Blocked by:** 06 (Activations take real time, and the stages show it).

**Status:** done — implemented and merged in ce5b7b4; a fault landing inside the interval ends the run
FAILED + FAULT under its own key, with the health reading on the following report and the Unit stayed spent;
the wire witness landed on the fault image at runK (bench-capture-fault-runK.log, 9 claims / 0 failures)

- [x] A fault raised while an Activation is running ends that Activation with stage FAILED and result FAULT
      — test_fault_ends_activation.c::test_fail_safe_mid_run_ends_activation_failed_with_fault: the
      strike lands strictly between grant and interval end by construction (fixed gap, asserted),
      EXECUTING is proven on the preceding tick, FAILED + FAULT arrives at the strike tick.
- [x] The state report that follows the failure carries the fault's health reading
      — same test (health FAULT, availability UNAVAILABLE on the pulled PAYLOAD_STATE, cause FUNCTION
      with requester pair 0); the self-clearing class's DEGRADED-then-clear variant is
      ::test_self_clearing_fault_mid_run_reports_degraded_then_clears.
- [x] The Unit spent at the start of the interval is not returned by the failure
      — same test: the pool still reads capacity minus the burst, EXHAUSTED, after the FAILED.
- [x] Operations requested afterwards are refused while the Fail-safe holds, exactly as they are today
      — same test's tail (REJECTED + INHIBITED with the fault's record beside it, restart still owed)
      and test_fault_injection.c::test_fail_safe_holds_until_restart_and_refuses_operations.
- [x] A fault raised between Activations does not fabricate a failure for a request that already completed
      — test_fault_between_activations_invents_no_failure.
- [x] Capture: an Activation ended FAILED with FAULT on the wire
      — .scratch/payload-protocol-conformance/bench-capture-fault-runK.log (dropper row on the fault
      image, 9 claims checked / 0 failures): the second `ARM grapple (fn 3)` step — the one under the
      adopted epoch 83 — fires the start and catches the strike on its 18th shot. The run is granted
      `stage=ACCEPTED result=UNKNOWN`, `EXECUTING` arrives on a later tick, and the Fail-safe ends the
      same request key: `op=ACTIVATE stage=FAILED result=FAULT fn=3 req=766438912`, logged as "FAILED at
      device time 1403.750 s, 0.501 s after the grant at 1403.249 s (device clock)". `health=FAULT` is on
      the Function's own `PAYLOAD_STATE` from that same instant ("first at device 1403.750 s", beside the
      `chg=POLICY` reports that pull fn 1 and fn 2 to `avail=UNAVAILABLE health=FAULT`), and the fault
      record reads `PAYLOAD_INHIBIT fn=1 iid=3 seq=1 mid=0 role=NONE state=FAULT reason=HEALTH`. The next
      `probe: operation=NONE` step shows the Fail-safe restarting the payload with the link surviving:
      "epoch 83 -> 84, device clock 1404.159 s", heartbeats unbroken across it. The same log carries the
      `INVALID_TARGET` fix on this image — the `ACTIVATE naming function_id 0` step answers
      "stage=REJECTED result=INVALID_TARGET fn=0".
      History kept honest: the three post-pass logs of the first round (run A, run B2 surface, run B
      cancel) ran with the fault profile off, so nothing landed inside a run to end it there, and fault
      runs A–J on this image each missed for a reason named in bench-capture-conformance.md §5 — none of
      them a firmware finding.

## Comments

- Mutation-checked per the setup commit's rule: the suite goes red when the configured fault gap or
  duration is changed, so the assertions track the row's numbers.
- The cause of the failure is re-noted through pm_note_change as PAYLOAD_CHANGE_SOURCE_FUNCTION with
  requester pair 0 — the one change-source path ticket 05 put in place; no second cause mechanism was
  added.
- **The bench fault build restarts the whole Instance on every strike.** Profile 2 arms a Fail-safe on the
  first tick of every Instance and seed 0 recomputes the same gap, so the payload restarts about every
  17 s (16.758802 s) whether or not a Client is talking to it — the board is cycling, not steady, and a
  capture that spans more than ~17 s has to expect the epoch to move under it. What makes the capture
  possible at all is `CONFIG_PGM_RESTART_INSTANCE_ONLY=y`: it keeps the serial link and the installed
  stream rules alive across the restart, so the frames of the strike tick reach the host. The default
  restart is a warm `sys_reboot`, which takes the CDC link with it and swallows the run's final status
  (fault runs A–C: the trio of FAILED/FAULT claims is simply absent, not wrong).
