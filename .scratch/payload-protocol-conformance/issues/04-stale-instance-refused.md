# 04: A stale Instance is refused

Tracked on GitHub as stopgap944/teensy_mavlink#10, closed here as a mirror.


**What to build:** A request naming an Instance the Payload Manager is no longer on is refused instead of
silently served, and the refusal names the epoch that is current so the Client can adopt it without a
second round trip. A request the old Instance had already accepted ends as a failure with the same reason
rather than being carried out on a replacement Payload that never heard of it. Note that epoch 0 counts as
stale, which is a change for the Client side as much as for the simulator.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Processing Order step 8, § Instance Changes.

**Blocked by:** None (can start immediately). Related to 03: the refusal is what makes the probe worth
sending, but neither gates the other.

**Status:** done — implemented and merged in 3c06085; a stale or zero epoch is refused
STALE_INSTANCE naming the current epoch and executes nothing, accepted runs end FAILED on restart,
and the review (b0af286) exempted the generic stop per § Stops step 8

- [x] A request naming Instance epoch 0 is refused with STALE_INSTANCE
      — test_stale_instance_refused.c::test_epoch_zero_request_refused_stale. Post-review the generic
      stop is exempt: test_stale_generic_disarm_still_acts (b0af286).
- [x] A request naming an epoch that is not current is refused with STALE_INSTANCE and names the current epoch
      — test_non_current_epoch_names_the_current_one, with test_current_epoch_still_accepted as the
      over-refusal guard.
- [x] A refused-stale request does not execute: no Unit spent, no state change, no window opened
      — test_stale_activate_executes_nothing (firearm row, where each of the three is visible on the
      wire); the stop exemption does not widen — test_stale_activate_still_refused_when_disarm_acts.
- [x] A request the current Instance had accepted ends FAILED with STALE_INSTANCE when the Instance goes away beneath it, and is never carried out on the replacement
      — test_accepted_request_ends_stale_when_instance_goes_away and
      test_replacement_instance_serves_a_request_under_the_new_epoch; the CANCELLING arm of the same
      loop is covered by test_cancellation_bound.c::test_restart_over_a_cancelling_request_fails_it_stale
      (4d19fc4); site: payload_manager_restart_instance,
      lib/payload_manager/payload_manager.c:400.
- [x] The status still answers its own request whatever epoch it names
      — test_epoch_zero_request_refused_stale asserts the refusal carries the request's own key
      (request_id, session_id, requester pair) beside the echoed `requested_instance_epoch`;
      test_repeat_of_stale_request_answers_recorded_refusal holds the key across a resend.
- [x] The bench harness sends the Instance it has adopted instead of epoch 0, and its existing scenarios stay green
      — bench_capture_bomb_pc.py / bench_capture_dropper_pc.py take `epoch = probe_epoch(cap)` and
      name it on every later request (bench_capture_dropper_pc.py:89-125, all `req(..., epoch=epoch)`);
      the pre-pass run of the same harness, epoch-adopting throughout
      (bench_capture_before_pc.py:97-113, 213), logged exit 0 with 19/19 claims held
      (bench-capture-before-prepass.log).
- [x] Capture: a stale-epoch request refused with the current epoch on the wire
      — .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log steps 2a/2b: an ARM grapple naming
      epoch 0 answers "op=ARM stage=REJECTED result=STALE_INSTANCE ... curep=2" (PASS names the current epoch),
      and the refusal executed nothing — PASS "staleness ran nothing: grapple stayed DISARMED", 0 state frames —
      while the identical ARM naming the adopted epoch 2 is COMPLETED/SUCCESS. Re-confirmed on the bomb row:
      bench-capture-bomb-surface-runB2.log steps 2a/2b (curep=4, "the staleness refusal executed nothing").

## Comments

- **Post-review correction (b0af286).** A generic STOP (DISARM/DEACTIVATE on a Function that does not
  advertise PROTECTIVE) is exempt from the stale-epoch refusal, per § Stops step 8: "a stop that
  carries epoch 0 acts on the current instance", so an epoch-lost Client's recovery DISARM still makes
  the Function safe. `is_generic_stop`, lib/payload_manager/payload_manager.c:2732; the ICD records the
  exception at §12 (:671-673) and the client guide checklist item 11.
- The probe keeps its step-6 UNSUPPORTED ahead of the step-8 guard, which is what lets a Client
  bootstrap from epoch 0 at all (test_probe_with_epoch_zero_is_unsupported_not_stale).
