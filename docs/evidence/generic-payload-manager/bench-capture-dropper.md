# Bench capture — dropper run (ticket 13)

Evidence for ticket 13, box 2, second half. The dropper is the single-Function
multiple-use type: one Function drawing eight items from its own pool.

- Device: Teensy 4.0, system id 2, component id 190, `/dev/cu.usbmodem21213101`.
- Build: integration branch tip `a0f3149`, payload type `PGM_PAYLOAD_DROPPER`,
  fault profile off, signing off.
- Row under test: payload id 12, category delivery, one Function "release"
  (`PAYLOAD_FUNCTION_TYPE` 502, `activation_pattern` 51), pool `resource_id` 1
  capacity 8, `burst_size` 1, safe separation window 2 s, `valid_for_msec` 1000.
- Method: `bench_capture_firearm2.py 12 1 8`, the same harness as the bomb and
  firearm runs, backlog burst discarded before any rate is read.
- Log: `bench-capture-dropper-runA.log`.

| Observation | Evidence |
| --- | --- |
| Identity as configured, reported on request | `PAYLOAD_INFO`: `pl=12 fn=1 type=502 caps=511 pat=51 plabel='dropper' flabel='release'` |
| The pattern on the wire is multiple-use | `pat=51` = `PAYLOAD_ACTIVATION_PATTERN_MULTIPLE` |
| A release spends exactly one item | `rem` 8 → 7 → 6 → … → 1 → 0, one report per activation |
| State reads the same before and after each action, as the pattern's own definition requires | `act=ARMED` before and after every spend, with only `PAYLOAD_RESOURCE` moving; no `COMPLETED` while items remained |
| Each release raises the separation window, and it clears on its own | `iid=1 reason=LOCKOUT` ACTIVE then `CLEAR`, 2 s later, every time |
| Exhaustion is reported | `PAYLOAD_RESOURCE ... rem=0 cap=8 state=EXHAUSTED` |
| Activation on a spent Function is refused with the pool beside it | `ACTIVATE` → `REJECTED / WRONG_STATE` alongside `state=EXHAUSTED` |
| Disarm still works after exhaustion | `DISARM` → `COMPLETED / SUCCESS` |
| Message set over the run | HEARTBEAT, PAYLOAD_STATE, PAYLOAD_RESOURCE, PAYLOAD_INHIBIT, PAYLOAD_OPERATION_STATUS; no ESAD frame, no event, no control-status frame |

## Finding

The dialect's definition of `MULTIPLE` says the function "advertises
`PAYLOAD_CAPABILITY_FLAGS_RESOURCE`, because its state reads the same before and
after each action and only `PAYLOAD_RESOURCE` shows that a unit has been used."
This run is the bench confirmation of that sentence against our own device: the
state ladder never moved off ARMED across seven spends, and the only frame that
showed progress was the resource report. It is also the confirmation that the
spec's "Modes are Functions" decision lands on the wire, since the dropper's one
Function is a Mode in the profile sense and needs no protocol of its own.
