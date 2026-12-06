# 08: Cancellation has a bound and a life cycle

Tracked on GitHub as stopgap944/teensy_mavlink#14, closed here as a mirror.


**What to build:** Asking the manager to stop an outstanding Activation gets an answer inside the declared
bound, and the answer can be a refusal that says the device has not decided yet — with the decision still
arriving, and still taking effect, afterwards. Before this ticket the exchange has no room to be interesting:
nothing runs long enough to be cancelled while it is running.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Stops (the response bound, the refusal at the bound,
a later decision reported with the cancelling and cancelled stages).

**Blocked by:** 06 (Activations take real time, and the stages show it).

**Status:** done — implemented and merged in 9e817a4 (the exchange itself in 2bda1fa); the cancel keeps
its declared bound — CANCELLING at receipt, CANCEL_REFUSED at the bound with the decision still
landing after — and the review (d7c33be) added the stop-UNSUPPORTED and EXPIRED answers

- [x] A cancel for a running Activation is answered within the declared bound
      — test_cancellation_bound.c::test_cancel_of_a_running_activation_is_answered_cancelling and
      ::test_the_refusal_reads_the_bound_declared_on_its_own_row.
- [x] When the device has not decided by the bound, the answer reports the current stage with the cancel-refused result
      — test_cancel_not_decided_at_the_bound_is_refused_then_lands;
      ::test_the_device_wait_decides_whether_the_bound_is_crossed shows the row's own
      `cancel_decision_usec` decides which side of the bound the answer falls on.
- [x] While a decision is pending the cancelling stage is reported, and the cancelled stage when it lands
      — the same pair: CANCELLING at receipt, CANCELLED + CANCELLED when the decision lands.
- [x] A decision after the bound still takes effect and is reported, and the Activation does not also complete
      — same refusal-then-lands test, plus ::test_a_cancelled_run_never_also_completes.
- [x] A stop that ends an outstanding Activation still reports CANCELLED with PREEMPTED, naming who sent the stop and the cause of the change
      — test_stop_still_preempts_an_outstanding_activation and
      ::test_the_cancel_ending_names_the_cancel_as_the_change_source; the requester-naming half rides
      ticket 05's path (test_state_change_source.c::test_stop_names_its_stopper_and_preemption_still_reads).
- [x] A cancel for a request that is not outstanding is refused without disturbing the outstanding one
      — test_cancel_of_a_finished_request_leaves_the_run_alone (answer from the record under the
      target's own key, no status under the outstanding key, which then still completes). Post-review
      this box's neighbourhood widened: a cancel naming an outstanding STOP now answers the target's
      stage with UNSUPPORTED (test_cancel_naming_an_outstanding_stop_is_unsupported), and a stale
      cancel answers EXPIRED (::test_cancel_that_arrives_past_its_lifetime_is_expired,
      ::test_cancel_within_its_lifetime_is_not_expired as the fresh control).
- [x] A cancel for a request that never existed is answered from the record rules, not treated as a success
      — test_cancel_of_a_request_never_seen_gets_no_status (§ Cancellation step 2: no record, no
      status — silence, not success), and ::test_cancel_of_a_function_that_declares_no_bound_is_unsupported
      for the never-cancellable branch.
- [x] Capture: a cancel accepted and then the cancelled status, both on the wire
      — .scratch/payload-protocol-conformance/bench-capture-bomb-cancel-runB.log steps C2/C3, on bomb
      command-detonate (the one shipped Function declaring cancel_response_usec, 500 ms): ACTIVATE req=68080994
      granted EXECUTING at [4.519], the same-write cancel answered "stage=CANCELLING ... cancel_t=3937125121199"
      at [4.519] and "stage=CANCELLED result=CANCELLED" at [4.619]; the PASSes hold that those three are every
      stage the key ever got ("COMPLETED never appeared for that key"), that both cancel answers echoed the
      cancel's own request_time, and that grant-to-cancelled ran 0.101 s inside the declared 0.5 s bound. The
      dropper row shows the no-bound branch beside it: UNSUPPORTED refusal, no CANCELLING/CANCELLED anywhere
      (bench-capture-dropper-runA.log 7b/7c).

## Comments

- **Post-review corrections (d7c33be).** A cancel naming an outstanding STOP answers UNSUPPORTED, not
  CANCEL_REFUSED — "a stop is never cancellable, whatever is declared" — and step 5's freshness rule
  is now judged: a cancel past its own `valid_for_msec` answers EXPIRED. The evidence above is the
  post-review suite. 4d19fc4 adds the CANCELLING arm to the Instance-restart path
  (test_restart_over_a_cancelling_request_fails_it_stale, relied on by ticket 04).
- **Latitude taken, not on the spec's latitude list** (now recorded in ICD §3 and §10):
  the `cancel_decision_usec` device-wait knob — without a wait of its own the declared bound is never
  crossed and the refusal answer could not be demonstrated anywhere; no shipped row sets it, so the
  refusal at the bound is proven at the seam only. And the rule that a Function with
  `cancel_response_usec` zero declares itself not cancellable and answers UNSUPPORTED — with no
  catalogue published (ADR-0005) the row is the declaration; only bomb `command-detonate` (500,000 µs)
  declares a bound. Not cancellable is not unstoppable: a stop still ends those runs CANCELLED with
  PREEMPTED.
- 9e817a4 pins every stage-and-result pair of the whole exchange against the dialect
  (test_every_pair_of_the_cancel_exchange_is_dialect_valid).
- The exchange is answered on PAYLOAD_OPERATION_STATUS only; a cancel has no COMMAND_ACK. The handler
  is handle_operation_cancel, lib/payload_manager/payload_manager.c:3386.
