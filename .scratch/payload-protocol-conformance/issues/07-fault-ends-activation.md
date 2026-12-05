# 07: A fault can end an Activation

**What to build:** An Activation that is running when the payload's own checks find a fault ends as a
failure rather than finishing successfully, which is the only way a failed Activation can be told apart
from a successful one. Before this ticket a fault could only refuse operations that had not started.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations ("One that a fault ends reports FAILED
with FAULT").

**Blocked by:** 06 (Activations take real time, and the stages show it).

**Status:** done — implemented and merged in ce5b7b4; a fault landing inside the interval ends the run
FAILED + FAULT under its own key, with the health reading on the following report and the Unit stayed spent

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
- [ ] Capture: an Activation ended FAILED with FAULT on the wire
      not shown by the post-pass captures, and left open: all three ran with the fault profile off ("fault profile
      off" in every log header of .scratch/payload-protocol-conformance/), so nothing landed inside a run to end it
      — no operation status carries result=FAILED and no report carries FAULT health in any of them. The claim
      stays host-suite evidence (test_fault_ends_activation.c) until the fault image is captured against a
      post-pass build; see bench-capture-conformance.md §3.

## Comments

- Mutation-checked per the setup commit's rule: the suite goes red when the configured fault gap or
  duration is changed, so the assertions track the row's numbers.
- The cause of the failure is re-noted through pm_note_change as PAYLOAD_CHANGE_SOURCE_FUNCTION with
  requester pair 0 — the one change-source path ticket 05 put in place; no second cause mechanism was
  added.
