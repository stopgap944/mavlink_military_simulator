#!/usr/bin/env python3
"""Fault run: watch a fault reach the wire, then reboot the link.

Built with CONFIG_PGM_FAULT_PROFILE=3, so the first strike is self-clearing and
the second is a Fail-safe that holds until the payload restarts. The board
performs that restart itself with sys_reboot, which drops the bench link, so this
capture keeps its own clock through the drop: it reads until the connector goes
silent, waits for the device to enumerate again, and reads the reports that come
back, which is the evidence that the epoch moved forward across the gap.

Usage: bench_capture_fault.py [capture_seconds]
"""
import glob
import os
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture import (Reader, build, cmd_long, decode, op_request,
                           NAMES, open_port)

CAPTURE = int(sys.argv[1]) if len(sys.argv) > 1 else 90
SILENCE_LIMIT = 3.0          # no frame for this long means the link dropped
NAMES_INV = {}
for k, v in NAMES.items():
    NAMES_INV.setdefault(v, k)

fd = open_port()
rd = Reader(fd)
t0 = time.monotonic()
last = t0
counts = {}
last_state = None
last_hb = None
gap = None
end = t0 + CAPTURE
restore_deadline = None


def name_of(mid):
    return NAMES_INV.get(mid, str(mid))


def show(name, dec):
    global last_state, last_hb
    if name == "PAYLOAD_STATE":
        # Collapse renewals: print a state report only when it says something
        # other than the last one, ignoring the counters that always move.
        key = "".join(f for f in dec.split()
                      if not f.startswith(("seq=", "ep=")))
        if key == last_state:
            return
        last_state = key
    if name == "HEARTBEAT":
        if dec == last_hb:
            return
        last_hb = dec
    print("%7.2f  %-24s %s" % (time.monotonic() - t0, name, dec))


def ingest(rows):
    global last
    for name, dec in rows:
        last = time.monotonic()
        counts[name] = counts.get(name, 0) + 1
        show(name, dec)


def pull(msg_name):
    rd.send(build(NAMES["COMMAND_LONG"],
                  cmd_long(512, NAMES[msg_name], 0, 0, 0)))


time.sleep(0.15)
rd.frames(time.monotonic() + 1.0)                     # discard the backlog burst
print("t        frame                    contents")


def pull_epochs(label):
    """Both epoch counters, before the gap and again after it.

    A disarmed payload with no state change emits no state report, so the
    instance epoch has to be asked for rather than waited for.
    """
    print("%7.2f  --- %s ---" % (time.monotonic() - t0, label))
    pull("PAYLOAD_CATALOGUE_STATUS")
    rd.send(build(NAMES["COMMAND_LONG"],
                  cmd_long(512, NAMES["PAYLOAD_STATE"], 0, 0, 0)))


pull_epochs("before the gap")
ingest([])
while True:
    if time.monotonic() > end:
        print("%7.2f  capture window elapsed%s"
              % (time.monotonic() - t0,
                 "" if gap is None else " after the link came back"))
        break
    rows = []
    try:
        for fr, at in rd.frames(time.monotonic() + 1.0):
            mid = fr[7] | (fr[8] << 8) | (fr[9] << 16)
            rows.append((name_of(mid), decode(mid, fr[10:10 + fr[1]])))
    except OSError as e:
        print("%7.2f  read failed on the dropped link: %s"
              % (time.monotonic() - t0, e))
        rows = []
        # Treat a failed read as silence already over the limit, so the reopen
        # path runs. It cannot be recorded as the last frame time.
        last = time.monotonic() - SILENCE_LIMIT - 1.0
    ingest(rows)
    if last and (time.monotonic() - last) > SILENCE_LIMIT:
        gap = time.monotonic() - t0
        print("%7.2f  LINK SILENT after %.2f s of traffic" % (gap, gap))
        try:
            os.close(fd)
        except OSError:
            pass
        back = time.monotonic() + 45
        rd = None
        while time.monotonic() < back:
            ports = glob.glob("/dev/cu.usbmodem*")
            for p in ports:
                try:
                    fd = open_port()
                    rd = Reader(fd)
                    break
                except OSError:
                    time.sleep(0.5)
            if rd:
                break
            time.sleep(0.5)
        if rd is None:
            print("device never came back within 45 s")
            break
        time.sleep(0.3)
        backrows = rd.frames(time.monotonic() + 1.5)
        print("%7.2f  LINK RESTORED after a %.2f s gap; the reopen dumped %d "
              "buffered frames" % (time.monotonic() - t0,
                                   time.monotonic() - t0 - gap, len(backrows)))
        restore_deadline = time.monotonic() + 14
        pull_epochs("after the gap")
        end = restore_deadline
        last = time.monotonic()

print("\n################ SUMMARY ################")
print("kinds seen: %s" % dict(sorted(counts.items())))
print("bad/resync bytes: %d" % rd.bad if rd else "n/a")
os.close(fd)
