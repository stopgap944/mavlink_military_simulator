# Live Bench run - the Bench Client against the dropper

Sitting: 2026-12-05/06. Branch `spec/client-sim`, tip `2585ca9` before these
records.
Board: Teensy 4.0 on `/dev/cu.usbmodem2101`, device `sys 2 / comp 190`.
Bench Client identity: `sys 1 / comp 1` (`MAV_COMP_ID_AUTOPILOT1`).
Suites at this tip: `make test` 24/24, and the `client_simulator` suite at 402
tests green (`./.client_venv/bin/python -m unittest`).

The drive is 14 key presses over the three dropper Functions: the state-rate
ladder first, then `1 A T D S` on the discrete `dropper/release`, then
`2 A T D S` on the continuous `dropper/marker-light`. Times below are host-side;
`events.jsonl` carries both directions with the host stamp of every frame, and
`metrics.jsonl` carries the exchange and cadence rows this file reads.

| file | what it is |
| --- | --- |
| `live-dropper-startup/` | one unattended startup run: greet, catalogue, clock burst |
| `live-dropper-runA/` | the acceptance drive, with its `drive.log` (census, unread bytes, summary) |
| `live-dropper-runB-session-id-first/` | first drive of the session-id check |
| `live-dropper-runB-session-id-repeat/` | the second drive of one boot, which is the case that used to answer `DUPLICATE` |

## 1. Startup chain holds

`live-dropper-startup/startup.log`:

```
startup assertion link: held - device sys 2 comp 190 answered
startup assertion clock-echo: held - 8 replies echoed a marker this Client asked
startup assertion clock-target: held - 8 answers named requester sys 1 comp 1
== startup complete: 3 assertions held
```

The catalogue came back with all three dropper Functions - `payload 12`
`function 1 dropper/release`, `function 2 dropper/marker-light`,
`function 3 dropper/grapple` - and the clock landed inside 0.8 ms on both runs
(`runA`: offset -1796583186925.296 ms, bound +/- 0.746 ms).

## 2. Lifecycle, discrete Function

`runA`, `dropper/release` (`function 1`). Ack latency is command to
`PAYLOAD_OPERATION_STATUS` on the same key; the first-stage column is the same
against the first stage report, which is where a `EXECUTING` answer matters.

| operation | stage | result | ack (ms) | first stage (ms) |
| --- | --- | --- | --- | --- |
| ARM | COMPLETED | SUCCESS | 1.563 | - |
| ACTIVATE | EXECUTING | UNKNOWN | 3.680 | 103.751 |
| DEACTIVATE | COMPLETED | SUCCESS | 2.165 | - |
| DISARM | COMPLETED | SUCCESS | 1.581 | - |

Inline acks land in the 1.5-3.7 ms band; the stage report that follows an
`EXECUTING` arrives at the next 100 ms manager tick, which is the 103.8 ms of
the ACTIVATE row and nothing more.

## 3. Renewal, continuous Function

`runA`, `dropper/marker-light` (`function 2`):

| operation | stage | result | ack (ms) | first stage (ms) |
| --- | --- | --- | --- | --- |
| ARM | COMPLETED | SUCCESS | 1.743 | - |
| ACTIVATE | ACCEPTED | UNKNOWN | 1.539 | 102.259 |
| DEACTIVATE | EXECUTING | UNKNOWN | 1.812 | - |
| DISARM | COMPLETED | SUCCESS | 1.621 | - |

The continuous Function answers the same key set, and its ACTIVATE is accepted
rather than refused once the Instance is fresh. On a board that had been sitting
with its rule table full, the same ARM came back `REJECTED` + `INHIBITED`; that
is device state, not the tool, and it is why the run below was taken after a
manager restart.

## 4. Stream rules, and what cadence could be read against

Every `PAYLOAD_STATE` rule the drive offered was refused - `COMMAND_ACK` for
`MAV_CMD_SET_MESSAGE_INTERVAL` with `result=1`
(`MAV_RESULT_TEMPORARILY_REJECTED`) at 50 Hz, at 25 Hz and at 10 Hz - on this
boot and on the boot after a manager restart. The rule the dialect allows for a
whole message kind (payload 0, function 0) would not install at any rung the
drive pressed. Filed rather than worked around; see *Open*.

Cadence was still measured, from what the device sent on its own:

| kind | installed | delivered | jitter | reports |
| --- | --- | --- | --- | --- |
| PAYLOAD_STATE | - | 2.86 Hz | 349.4 ms | 23 |
| PAYLOAD_INHIBIT | - | 0.61 Hz | 823.3 ms | 4 |
| PAYLOAD_INFO | - | - | - | 3 |

The installed column is blank because no rule installed; the delivered column
is the gap between what arrived, which for `PAYLOAD_STATE` is renewal and
change traffic rather than a stream. The tool prints the blank rather than
inventing a rate.

## 5. Six things only the live Bench link showed

Each was invisible to the fake link, and each is fixed on this branch with a
test that fails without it.

| commit | what the wire showed | what changed |
| --- | --- | --- |
| `9ab0006` | 78-102 bytes the parser refused, in 3 refusals a run, mostly a CDC backlog on open | a refused chunk is recorded raw and the run carries on; the census counts the bytes |
| `7d9d4a0` | with `requester_component_id` 0 the manager answered nothing at all - the request was not even recorded | the Client names itself `MAV_COMP_ID_AUTOPILOT1`, which is a nonzero component the manager will answer |
| `b667c81` | a batch of reports arriving in one read printed as a delivered rate of some 14,000 Hz | a batch is counted as the reports it carries, not as one arrival |
| `de2d122` | a refused rung left the ladder where it was, so every later press was refused again | the ladder moves on past a rung the bench refused |
| `cc2d913` | rules the run installed stayed on the link after it ended, filling the eight-entry table a manager restart is the only thing to clear | the run takes its own rules off the link (`interval -1`) before it closes |
| `2585ca9` | the second drive of one boot answered `UNKNOWN` + `DUPLICATE` for all eight operations and executed none of them | the command line draws a nonzero session id per run, as `military.xml` asks; `runB` is that drive, now green |

`runB-session-id-repeat` is the drive that used to be swallowed: `ARM` and
`DISARM` both end `COMPLETED` + `SUCCESS`, because the run carried a session id
the device had not been asked with before.

## 6. Not proven here

- **Cadence against an installed state rate.** No wildcard `PAYLOAD_STATE` rule
  would install on this bench at any rung, so the installed side of the
  comparison is blank on every run in this directory.
- **The key legend on a real terminal at 60x14.** The pinned size drops the
  legend line; the run reads the panel by its rows, not by the legend.
- **Cancellation and the deliberate replay on hardware.** The drive never
  pressed `X` or the deliberate key.
- **A second requester on the link.** The guide's two-Client case is still only
  proven at the seam.
- **`TIMESYNC` direction.** The firmware's convention is still the reverse of
  `common.xml`; issue #4 stands and this run changed nothing there.

## 7. Open, answered: the wildcard PAYLOAD_STATE refusals (issue #37)

The refusals are the dropper row's budget, read correctly. The row ships
`bench_link_periodic_budget_fps` 6, not the 200 fps of the bomb and firearm
rows (ICD §3), so the runtime suspension stays reachable on the bench, and a
wildcard is charged the row's inventory of 4 records per record type. A
wildcard `PAYLOAD_STATE` rule is therefore charged 4 x its rate - 200, 100
and 40 frames/s at the drive's 50, 25 and 10 Hz rungs - against those 6, and
is refused before any rule exists to load the schedule. The wildcard is a
valid shape for `PAYLOAD_STATE` (0 is the wildcard at every selector level,
ICD §6); the ladder's 1 Hz rung - 4 records x 1 frame/s = 4 - fits and
installs across every Function, which the live drive never pressed. And a
bare `COMMAND_ACK` is the whole answer for cmd 511: rule commands answer on
the ack, only operation requests answer with `PAYLOAD_OPERATION_STATUS`. The
shipped rows now pin all of this in `test_stream_capacity.c`.
