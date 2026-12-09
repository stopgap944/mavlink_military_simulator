# Live Bench run - witnessC, the report-kind toggles on the dropper row

Sitting: 2026-12-09. Branch `spec/client-sim`, tip `d1aad4c` - the first live
press of the toggles that commit re-rung; they had only ever run against the
host fakes before today.
Board: Teensy 4.0 on `/dev/cu.usbmodem101`, device `sys 2 / comp 190`, running
the dropper row built the way `bench-capture-conformance.md` documents it
(`west build -b teensy40 -s payload_manager_firmware -d build/teensy40-dropper
--pristine=always -- -DCONFIG_PGM_PAYLOAD_DROPPER=y`, flashed with
`teensy_loader_cli --mcu=imxrt1062 -v -w`, one press of the program button;
this loader, `teensy_loader_cli` 2.3, booted the app itself - "Booting", exit 0, no second press).
Bench Client identity: `sys 1 / comp 1`. Fresh boot, epoch 1, no rules
installed at attach.

| file | what it is |
| --- | --- |
| `live-dropper-2026-12-09-witnessC-report-toggles/` | the drive, with `drive.log`, `events.jsonl`, `metrics.jsonl` and the `toggles.script` it replayed |

## 1. The drive

`toggles.script` runs through the scripted key path (`--script`), which is how
the two-character toggle tokens are pressed: the interactive raw reader hands
over one character per key event, and `keymap.lookup` wants the whole `-i` -
an earlier interactive attempt at this sitting printed `key '-' is not mapped
yet` and `key 'i' is not mapped yet` for the pair. The scripted path feeds the
same session seam a real operator drives. Steps: 20 waits (let the startup
chain answer), `-i` (install PAYLOAD_INFO), 100 waits (~5 s hold), `-i`
(remove), `-r` (install PAYLOAD_RESOURCE), 60 waits, `q`.

The commentary lines, verbatim from `drive.log`:

```
send Stream rule PAYLOAD_INFO  interval 1000000 us
remove Stream rule PAYLOAD_INFO  interval -1
send Stream rule PAYLOAD_RESOURCE  interval 1000000 us
Stream rule PAYLOAD_RESOURCE refused: TEMPORARILY_REJECTED - the schedule's
worst-case load does not fit the bench link's periodic budget, or the rule
table is full - nothing changed on the device
```

## 2. What the wire said

| events seq | direction | frame | outcome |
| --- | --- | --- | --- |
| 36 | tx | `COMMAND_LONG cmd=511 p1=53100 p2=1000000 p3=0` key `-i` | PAYLOAD_INFO wildcard at the 1 Hz rung |
| 37 | rx | `COMMAND_ACK cmd=511 result=0` | **ACCEPTED** - kind-level install at interval 1000000 us |
| 69 | tx | `COMMAND_LONG cmd=511 p1=53100 p2=-1` key `-i` | removal, acked `result=0` at seq 70 |
| 71 | tx | `COMMAND_LONG cmd=511 p1=53102 p2=1000000 p3=0` key `-r` | PAYLOAD_RESOURCE wildcard at the same rung |
| 72 | rx | `COMMAND_ACK cmd=511 result=1` | **TEMPORARILY_REJECTED** - the record-level kind, refused with the budget wording, not a generic fault line |

Between the install ack and the removal, 15 `PAYLOAD_INFO` frames arrived:
each of the three Functions delivered 5, at t = 1.1, 2.1, 3.2, 4.2, 5.2 s
after the ack, inter-arrival gaps 1.004-1.058 s (the extra over the nominal
second is the 100 ms manager tick). Three Functions x 1 Hz = 3 fps against
the row's 6 fps periodic budget - the arithmetic `d1aad4c` promises, now seen
on the board. The record-level wildcard charges four Functions x four records
x 1 Hz = 16 fps against that same budget, and the refusal above is what the
row answers it with; the Client's panel followed the device (`-r` installed
nothing - the census shows zero `PAYLOAD_RESOURCE` frames).

Run summary, verbatim: `run summary: 4 key presses, 0 operations sent, 56
frames seen from sys 2 comp 190, clock offset -1796846091616.034 ms, bound
+/- 1.052 ms (host-side)`. The run left nothing installed: the INFO rule
removed under its own ack and the RESOURCE install never took.

## 3. Not proven here

- `-n` (PAYLOAD_INHIBIT) and `-m` (PAYLOAD_MEASUREMENT) toggles - same
  record-level arithmetic as `-r`, not pressed this sitting.
- A refusal with a result other than `TEMPORARILY_REJECTED` (the generic
  wording branch) - the board had no reason to answer any other way.
- The interactive dash-key gap noted above is client behaviour observed in
  passing, not something this sitting set out to witness or change.
