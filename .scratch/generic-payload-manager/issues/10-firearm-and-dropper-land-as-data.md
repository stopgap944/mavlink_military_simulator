# 10: Firearm and dropper land as data

**What to build:** The other two simulated payload types arrive as rows in the payload configuration table
rather than as new protocol logic, which is the proof that the table is genuinely data. One firmware image
simulates any of the three, chosen at compile time.

**Blocked by:** 05 (Activation and the shared resource pool), 06 (Safe separation inhibit and its
countdown).

**Status:** done — implemented in `287d0bd`/`42454ab`, branch tip `62a3a68`; both types captured on
flashed hardware, and the last open field (the fault timings coming from the row) closed by a host
test rather than another flash.
(both images captured faults off; the profile-3 fault run held 5 s, the bomb row's hold), so their
gap and hold values are shown nowhere driving anything

- [x] The firearm presents two Functions — semi-auto and full-auto — both cargo dispensing and
      multiple-use, both advertising the same capability set as the bomb's Functions. — Run A's
      wildcard request returned `pl=10 fn=1 type=503 caps=511 pat=51 ... flabel='semi-auto'` and
      fn=2 `full-auto`; `test_firearm_enumeration` (`tests/test_firearm_and_dropper.c`) checks both
      `CARGO_DISPENSING` types, `MULTIPLE` patterns and
      `capability_flags == BOMB_BASE_CAPABILITIES`.
- [x] Both firearm Modes draw on one shared magazine: one round per semi-auto activation, a configured
      burst of rounds per full-auto activation. — Run A: one semi-auto `ACTIVATE` moved `fn=1 res=1`
      `rem=30 → 29`, one pool reported under both Modes; run B: six fn=2 activations ran `rem`
      28 → 23 → 18 → 13 → 8 → 3, five per activation. Seamed by
      `test_firearm_burst_spends_one_activation_one_action`.
- [x] Firearm exhaustion and replenishment behave as the bomb's pool already does, with no new state
      machine. — Run B: the last burst spent the three units left into
      `rem=0 cap=30 state=EXHAUSTED`, then `ACTIVATE` came back `REJECTED result=WRONG_STATE` and
      `DISARM` `COMPLETED / SUCCESS`; `test_firearm_exhaustion_and_replenishment` shows a changed
      epoch refilling and lifting `COMPLETED` to `DISARMED` — the ladder the bomb's
      `test_activation_resource_pool` already pins, through the same core path.
- [x] The dropper presents one Function, cargo release, multiple-use, with its own item count. —
      `bench-capture-dropper.md` shows `PAYLOAD_INFO ... pl=12 fn=1 type=502 caps=511 pat=51
      plabel='dropper' flabel='release'`; its log spent `rem` 8 → 7 → … → 0 against `cap=8`, one
      item per release, `PAYLOAD_STATE` never leaving `ARMED` while items remained. Seamed by
      `test_dropper_enumeration` and `test_dropper_multiple_use_exhaustion_replenishment`.
- [x] Payload identity distinguishes the three types so a log says which payload type produced it without
      knowing what was flashed. — The captures carry `pl=10 plabel='firearm'` and
      `pl=12 plabel='dropper'` on the wire, and `test_firearm_enumeration` /
      `test_dropper_enumeration` check ids 10 and 12 against each other and against the bomb's 11.
- [x] Compile-time selection picks the type and nothing else changes; the bomb's behaviour is unchanged by
      the ticket. — `Kconfig`'s `PGM_PAYLOAD_*` choice defaults to `PGM_PAYLOAD_BOMB` and
      `src/main.c:221` swaps only which `pm_config` row boots; both new images built from tip
      `a0f3149` ran the same harness as the bomb run, and all ten host suites — every bomb suite
      among them — pass at HEAD (`make test`, 10/10).
- [x] Each type's validity period, capacity, burst size, labels, fault profile and default intervals
      come from its row. — The fault fields were the only ones unproven, because every other fault
      case copies the bomb row and overwrites them. Closed by
      `test_the_fault_timer_reads_the_numbers_on_its_own_row`, which takes `pm_config_firearm` as it
      stands with only the profile raised and asserts the strike waits out the firearm's own 4 s
      minimum, lands inside its 15 s maximum, holds its own 3 s rather than the bomb's 5 s, and
      reports the firearm's `payload_id`. Mutating the hold expectation by two seconds fails the
      suite, so the assertion carries weight.
- [x] The proximity Function keeps its self-activating flag and the bomb keeps no protective flag. —
      `test_payload_manager.c:87` still pins proximity at `capability_flags == 1023`, the 511 base
      plus `SELF_ACTIVATING` (`src/payload_manager.c:63`), and command-detonate at 511; the new
      rows advertise exactly the bomb's base 511 (`test_firearm_and_dropper.c:105`,
      `test_dropper_enumeration`) and the wire agrees at `caps=511`, so no Function picked up
      `PROTECTIVE` (ADR-0007, ICD §3).
