# 10: An indefinitely repeatable Function never completes

Tracked on GitHub as stopgap944/teensy_mavlink#16, closed here as a mirror.


**What to build:** A Function that can be operated over and over without consuming anything reports each
operation as successfully completed but never reaches the spent-looking lifecycle state, so a Client cannot
mistake it for something used up. The dialect names the pattern; no row uses it yet.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (activation-pattern table, the
indefinitely-repeatable row: never the completed state).

**Blocked by:** None (can start immediately).

**Status:** done — implemented and merged in 6d1db74; the dropper's `grapple` carries INDEFINITE, every
Activation completes with SUCCESS and the state after is never COMPLETED — no core change, the row and
the suite prove the pattern the generic machinery already honoured

- [x] A Function configured with the indefinitely repeatable pattern completes each Activation with SUCCESS
      — test_indefinite_never_completes.c::test_each_activation_completes_success_never_completed, on
      the row pinned by ::test_the_dropper_row_carries_the_indefinite_pattern.
- [x] Its state after an Activation is armed, disarmed or inactive, and never completed
      — same test: the state after each COMPLETED + SUCCESS is ARMED, never COMPLETED
      (`PAYLOAD_ACTIVATION_STATE`: an INDEFINITE Function never reports COMPLETED).
- [x] It reports no resource and does not draw on the shared pool
      — test_reports_no_resource_and_draws_nothing_from_the_pool (no RESOURCE capability advertised,
      the pool count unmoved across runs).
- [x] Activations repeated back to back all complete, with no exhaustion at any count
      — test_twelve_back_to_back_grabs_all_complete (twelve grabs on the eight-item payload, all
      complete).
- [x] Which row carries the indefinitely repeatable pattern is recorded in the interface control document
      — ICD §3 Function rows, docs/interface-control-document.md:142: Dropper function 3 `grapple`,
      `CARGO_GRIPPER`, pattern `INDEFINITE`, caps 408 with no `RESOURCE`; §8 states its post-run
      reading (:496).
- [x] Capture: two Activations in a row with no completed state and no resource report between them
      — .scratch/payload-protocol-conformance/bench-capture-dropper-runA.log steps 6.1/6.2: back-to-back ACTIVATEs
      of grapple (req=65877443, req=65877444) both end COMPLETED/SUCCESS on 0.801 s runs, and the PASS holds the
      lifecycle reading — "the INDEFINITE Function never reported the COMPLETED lifecycle state -> states seen for
      fn 3: ['ACTIVATING', 'ARMED']". Nothing resource-wise sits between them: the run's single PAYLOAD_RESOURCE
      frame is step 4b's release spend (summary: PAYLOAD_RESOURCE 1 over 360 frames).

## Comments

- **Row change.** The dropper row gained this Function (fn 3 `grapple`) with the pass — the row went
  from `release` alone to `release` + `marker-light` (ticket 09) + `grapple`, within the
  PM_MAX_FUNCTIONS capacity. No core behaviour was added: the generic run machinery already conformed
  to the pattern, and the ticket's job was the row plus the proof.
