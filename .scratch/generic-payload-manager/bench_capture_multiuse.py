#!/usr/bin/env python3
"""Bench capture for a multiple-use payload type (firearm, dropper).

Reuses the harness the bomb run established in bench_capture.py: standard
library only, hand-parsed MAVLink v2 frames, CRC validated against the
generated headers, and the CDC ring backlog drained before any rate is read.

Usage: bench_capture_multiuse.py <payload_id> [max_activations]
  10 = firearm (two Modes on one 30-unit magazine, full-auto burst 5)
  12 = dropper (one Function, 8 items)
"""
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture import (Reader, build, cmd_long, decode, op_request,
                           timesync, IDS, NAMES, open_port)

PAYLOAD = int(sys.argv[1]) if len(sys.argv) > 1 else 10
MAX_ACTIVATIONS = int(sys.argv[2]) if len(sys.argv) > 2 else 8

fd = open_port()
rd = Reader(fd)
t0 = time.monotonic()
master = []

REQ_BASE = int(time.time() * 1000) & 0x3FFFFFFF
req_n = [0]


def step(label, frames=None, window=1.5):
    for f in (frames or []):
        rd.send(f)
    deadline = time.monotonic() + window
    got = []
    for fr, at in rd.frames(deadline):
        msgid = fr[7] | (fr[8] << 8) | (fr[9] << 16)
        dec = decode(msgid, fr[10:10 + fr[1]])
        t = at - t0
        master.append((t, msgid, dec))
        got.append((t, msgid, dec))
    print("\n=== %s ===" % label)
    for t, msgid, dec in got:
        print("  [%7.3f] %-28s %s" % (t, IDS.get(msgid, msgid), dec))
    if not got:
        print("  (no reply in window)")
    return got


def op(operation, fn):
    req_n[0] += 1
    return build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                 op_request(operation, PAYLOAD, fn, 1, REQ_BASE + req_n[0]))


def request_report(msg_name, fn=0, record=0):
    return build(NAMES["COMMAND_LONG"],
                 cmd_long(512, NAMES[msg_name], PAYLOAD, fn, record))


ARM, DISARM, ACTIVATE, DEACTIVATE = 15, 51, 60, 85

# ---- drain the backlog burst pushed on open; never measure rates across it ----
time.sleep(0.15)
drained = rd.frames(time.monotonic() + 1.0)
kinds = {}
for fr, at in drained:
    k = IDS.get(fr[7] | (fr[8] << 8) | (fr[9] << 16), str(fr[7]))
    kinds[k] = kinds.get(k, 0) + 1
print("=== initial drain (discarded backlog burst, first 1.0 s) ===")
print("  drained %d frames: %s" % (len(drained), dict(sorted(kinds.items()))))
print("  bad/resync bytes: %d" % rd.bad)

step("enumerate: PAYLOAD_INFO wildcard -> one record per Function",
     [build(NAMES["COMMAND_LONG"],
            cmd_long(512, NAMES["PAYLOAD_INFO"], 0, 0, 0))], 1.6)
step("catalogue status",
     [request_report("PAYLOAD_CATALOGUE_STATUS")], 1.4)
step("pool at rest: one-shot resource -> capacity and full remaining",
     [request_report("PAYLOAD_RESOURCE")], 1.4)

step("arm Function 1 -> ARMED report", [op(ARM, 1)], 1.6)
step("activate Function 1 -> spends ONE unit and returns ARMED, not COMPLETED",
     [op(ACTIVATE, 1)], 2.0)
step("pool after one spend", [request_report("PAYLOAD_RESOURCE")], 1.4)

step("arm Function 2 (the other Mode) -> shared pool, not a second one",
     [op(ARM, 2)], 1.6)
step("activate Function 2 -> ONE activation spends the whole burst",
     [op(ACTIVATE, 2)], 2.0)
step("pool after the burst", [request_report("PAYLOAD_RESOURCE")], 1.4)

for i in range(MAX_ACTIVATIONS):
    got = step("drain burst %d" % (i + 1), [op(ACTIVATE, 2)], 1.8)
    pool = [d for _, m, d in got
            if IDS.get(m) == "PAYLOAD_RESOURCE"]
    state = [d for _, m, d in got
             if IDS.get(m) == "PAYLOAD_STATE"]
    if any("EXHAUSTED" in str(d).upper() for d in pool) or \
       any("COMPLETED" in str(d).upper() for d in state):
        print("  >>> pool exhausted / Function completed at burst %d"
              % (i + 1))
        break

step("activate again once spent -> refused, not silently accepted",
     [op(ACTIVATE, 2)], 1.6)
step("disarm Function 2 -> DISARMED report, and no further spends",
     [op(DISARM, 2)], 1.6)

print("\n################ SUMMARY ################")
counts = {}
for t, msgid, dec in master:
    k = IDS.get(msgid, "id%d" % msgid)
    counts[k] = counts.get(k, 0) + 1
print("payload under test: %d" % PAYLOAD)
print("capture span: %.2f s, %d frames, %d bad/resync"
      % (time.monotonic() - t0, len(master), rd.bad))
for k in sorted(counts):
    print("  %-30s %d" % (k, counts[k]))
absent = [n for n in ("ESAD_STATE", "ESAD_ARMING", "COMPONENT_METADATA",
                      "PAYLOAD_EVENT", "CONTROL_STATUS",
                      "PAYLOAD_OPERATION_CANCEL")
          if n in NAMES and n not in counts]
print("checked absent from the whole capture: %s" % ", ".join(absent))
os_close = True
if os_close:
    import os
    os.close(fd)
