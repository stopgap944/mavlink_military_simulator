#!/usr/bin/env python3
"""Firearm follow-up: spend the shared magazine through both Modes.

The first firearm capture showed arming the second Mode refused INHIBITED while
the payload-wide safe separation lockout held, and never retried. This run waits
for the lockout to clear, then fires each Mode and drains the magazine, printing
one line per activation so the spend is legible.

Usage: bench_capture_firearm2.py [payload_id] [function_id] [activations]
"""
import os
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture import (Reader, build, cmd_long, decode, op_request,
                           NAMES, open_port)

PAYLOAD = int(sys.argv[1]) if len(sys.argv) > 1 else 10
FN = int(sys.argv[2]) if len(sys.argv) > 2 else 2
N_ACT = int(sys.argv[3]) if len(sys.argv) > 3 else 8

fd = open_port()
rd = Reader(fd)
t0 = time.monotonic()
REQ_BASE = int(time.time() * 1000) & 0x3FFFFFFF
n = [0]
seen = {}


def collect(window):
    out = []
    for fr, at in rd.frames(time.monotonic() + window):
        mid = fr[7] | (fr[8] << 8) | (fr[9] << 16)
        name = NAMES_INV.get(mid, str(mid))
        out.append((at - t0, name, decode(mid, fr[10:10 + fr[1]])))
    return out


NAMES_INV = {}
for k, v in NAMES.items():
    NAMES_INV.setdefault(v, k)


def op(operation, fn):
    n[0] += 1
    rd.send(build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                  op_request(operation, PAYLOAD, fn, 1, REQ_BASE + n[0])))


time.sleep(0.15)
rd.frames(time.monotonic() + 1.0)          # discard the backlog burst
print("t        event")


def note(label, rows):
    for t, name, dec in rows:
        seen[name] = seen.get(name, 0) + 1
        if name in ("PAYLOAD_OPERATION_STATUS", "PAYLOAD_RESOURCE",
                    "PAYLOAD_INHIBIT"):
            print("%7.2f  %-24s %s" % (t, name, dec))
    if not rows:
        print("%7.2f  %-24s (nothing)" % (time.monotonic() - t0, label))


# arm and fire the first Mode, then wait out the payload-wide lockout
op(15, 1)
note("arm fn1", collect(1.5))
op(60, 1)
note("activate fn1", collect(2.0))
print("%7.2f  waiting for the lockout to clear" % (time.monotonic() - t0))
for _ in range(20):
    rows = collect(1.0)
    if any(nm == "PAYLOAD_INHIBIT" and "CLEAR" in str(d) for _, nm, d in rows):
        note("lockout cleared", rows)
        break

# now the second Mode can be armed; fire it and drain the magazine
op(15, FN)
note("arm fn%d" % FN, collect(1.5))
for i in range(N_ACT):
    op(60, FN)
    note("activate fn%d #%d" % (FN, i + 1), collect(1.6))

op(51, FN)
note("disarm fn%d" % FN, collect(1.5))

print("\nmessage kinds seen:", dict(sorted(seen.items())))
import os as _os
_os.close(fd)
