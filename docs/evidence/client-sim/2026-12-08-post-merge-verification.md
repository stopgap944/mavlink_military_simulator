# Live Bench run - post-merge witnesses for #38 and #37

Sitting: 2026-12-08. Branch `spec/client-sim`, tip `286cc7c`, carrying the
two merged fixes: `8f73aa5` (issue #38, CDC emits dropped while DTR is down)
and `41d2694` (issue #37, wildcard `PAYLOAD_STATE` refusals tested against the
dropper row's own budget).
Board: Teensy 4.0 on `/dev/cu.usbmodem101`, device `sys 2 / comp 190`.
Bench Client identity: `sys 1 / comp 1`. Nothing on the bench changed except
the flashed image; no firmware or client code was edited this sitting.

Two images were flashed, both built from this tree. The first was a bare
`make teensy40`, whose Kconfig default (`default PGM_PAYLOAD_BOMB`) presents
the **bomb** row - that drive is section 3. The witness image is the dropper
row, built the way `bench-capture-conformance.md` documents it:

```
west build -b teensy40 -s payload_manager_firmware -d build/teensy40-dropper \
  --pristine=always -- -DCONFIG_PGM_PAYLOAD_DROPPER=y
teensy_loader_cli --mcu=imxrt1062 -v -w build/teensy40-dropper/zephyr/zephyr.hex
```

Each flash took one press of the program button (the loader waits at
`Found HalfKay Bootloader` until the board appears).

| file | what it is |
| --- | --- |
| `live-dropper-2026-12-08-witnessA-open1/` | startup run on a fresh boot, port unheld for ~2 min before the open |
| `live-dropper-2026-12-08-witnessA-open2/` | the second fresh open, 15 s of closed-port emitting in between |
| `live-dropper-2026-12-08-witnessB-1hz-rung/` | the state-rate ladder to its fourth rung, with `drive.log` |
| `live-dropper-2026-12-08-bombrow-default-build/` | the same ladder against the default-build bomb row (section 3) |

## 1. #38 - the open-time backlog is gone

Baseline, the 2026-12-05/06 runs (`live-dropper-startup`, `live-dropper-runA`,
`live-dropper-runB-session-id-first`): 78-112 unread bytes in 3 refusals every
run, the largest refusal first, at the moment the port opened. The one old
run that reopened immediately after another had held the port
(`live-dropper-runB-session-id-repeat`) already read 0 - the backlog is what
piles up while nobody holds the port.

After `8f73aa5`, two fresh opens of the same port:

| run | unread bytes | refusals | UNREAD rows in events.jsonl |
| --- | --- | --- | --- |
| `witnessA-open1` | 0 | 0 | 0 |
| `witnessA-open2` | 0 | 0 | 0 |

Both runs held the startup chain: `device sys 2 comp 190 answered`, the clock
echoed 8 markers, 8 answers named `sys 1 comp 1`, `== startup complete: 3
assertions held`. Not even the ring-tail residue the code comment allows
appeared - the ring was already empty when each opener arrived.

## 2. #37 - the 1 Hz rung installs and streams

The ladder was pressed on the real client: `r` four times into
`--interactive` (50, 25, 10, 1 Hz), held ~12 s, `q`. Every press went out as
`COMMAND_LONG cmd=511, p1=53101, p3=p4=p5=0` - the wildcard - with only p2
moving. On the wire:

| press | p2 (interval us) | COMMAND_ACK cmd=511 result |
| --- | --- | --- |
| 1 (50 Hz) | 20000 | 1 (TEMPORARILY_REJECTED) |
| 2 (25 Hz) | 40000 | 1 (TEMPORARILY_REJECTED) |
| 3 (10 Hz) | 100000 | 1 (TEMPORARILY_REJECTED) |
| 4 (1 Hz) | 1000000 | 0 (ACCEPTED) |

The 10 Hz spot-check is the third row: still refused, as the dropper row's
6 fps budget demands (4 records x 10 = 40).

The cadence after the accepted rung: 33 `PAYLOAD_STATE` frames, every one of
them after the `result=0` ack - the three refusals changed nothing on the
device, and zero frames arrived before the install. The first frame landed
1.075 s after the ack, one interval, and then each of the three Functions
streamed its own state once per second: fn 1, 2 and 3 each delivered 11
frames with inter-arrival deltas of 1015-1079 ms (the extra is the 100 ms
manager tick), mean 0.95 Hz each, 3.02 Hz as one kind on the link. The run's
cadence row reads `installed_hz 1.0, delivered_hz 3.024, reports 33`; its
jitter figure (748.6 ms) is the cross-Function mix, not the per-Function one.
The run took its rule off the link (`interval -1`) before closing, so the
next opener inherits an empty table.

## 3. The default build is the bomb row - the ladder reads differently there

The first flash was the bare `make teensy40` output, which Kconfig defaults to
the bomb row (`payload 11`, `bomb/command-detonate`, `bomb/proximity`). On
that row the periodic budget is 200 fps, so the same four-press ladder came
back `result=0` at every rung - a 50 Hz wildcard is charged 4 x 50 = 200,
which fits the bomb row exactly. That is the same budget arithmetic
`41d2694` pins in `test_stream_capacity.c`, read off the other row, and it is
why the witness image needed the `-DCONFIG_PGM_PAYLOAD_DROPPER=y` build. The
run is kept as `live-dropper-2026-12-08-bombrow-default-build/`; it also read
0 unread bytes.

## 4. Not proven here

- **The raw pymavlink probe.** The client's own ladder carried the witness,
  so the fallback probe (a bare sys 1 comp 1 `COMMAND_LONG`) was never sent.
- **The removal ack.** The drive quit on `q` before the `interval -1`
  acknowledgement arrived; the removal is recorded as sent, not as answered.
- **A torn frame at open.** With nothing left in the ring there was no
  mid-frame greeting to re-sync on this sitting, so the parser's
  refused-chunk path simply never ran.
- **A second requester, cancellation, and the deliberate replays** - unchanged
  from the conformance round's open list.
- The untracked `2026-12-07T*` run dirs belong to an earlier sitting and were
  left exactly as found.
