#!/usr/bin/env python3
"""Dropper row on the fault image: an Activation that ends FAILED with FAULT
health - the ticket 07 outcome - caught mid-run, not inferred.

What CONFIG_PGM_FAULT_PROFILE=2 does, from payload_manager.c: every strike
is a Fail-safe (pm_fault_strike_is_fail_safe), so every strike asks for a
restart and holds health=FAULT and the fault record at state FAULT until the
payload restarts. The timer arms on the first tick of each Instance and draws
from the seeded xorshift32; the seed never advances across boots, so the gap
repeats: each Instance strikes exactly one recomputed gap (16.758802 s with
seed 0) after its first tick. A strike only ends an Activation - FAILED +
FAULT under the run's own key - while a Function sits ACTIVATING with a live
run; a strike that lands on ARMED, ACTIVE or DISARMED shows no status at
all, only the restart consequence. The marker light (fn 2, 2 s to strike) is
the widest ACTIVATING window on the row; the grapple (750 ms) is the tight
one; the bomb and firearm rows, whose ACTIVATING lasts a single tick, are
uncatchable by any schedule like this one.

Restart mode decides what the wire keeps. The default restart is a warm
sys_reboot: the strike tick's whole emit is queued into the CDC buffer and
the USB reset follows microseconds later, so the host loses the FAILED
status, the FAULT health and the FAULT record together - run B of this
capture proved it, mid-run straddle and all. This driver therefore expects
the fault image built with CONFIG_PGM_RESTART_INSTANCE_ONLY=y: the Fail-safe
restarts the Instance instead, the link survives, the strike tick's frames
arrive, and the probe after the strike answers the next epoch. The driver
still tolerates the warm build: it reports the trio as lost to the reboot
rather than pretending.

The board therefore re-strikes every Instance gap forever (link drops each
time on the warm build, stays up on the instance-only one), so the driver
attaches at any point of the cycle, computes the next strike from the device
clock the probe reports, and times the ACTIVATE to straddle it. The fault
path emits no STATUSTEXT (the manager's only one is the capacity pair); none
is expected here.

Usage: python3 bench_capture_fault_pc.py > bench-capture-fault-runC.log 2>&1
Exit code 0 = every labelled claim was seen on the wire.
"""
import glob
import os
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
import bench_capture_base
from bench_capture_base import (NAMES, OP_REQUESTER_COMP, Capture, build,
                                finish, header, load_row, op_request,
                                open_port, only)

ARM, ACTIVATE, PROBE = 15, 60, 0
SESSION = 1
REQ_BASE = int(time.monotonic() * 1000) & 0x3FFFFFFF

ROW, FNS = load_row("dropper")
SCALE = ROW.get("bench_time_scale", 1.0) or 1.0
PAYLOAD = int(ROW["payload_id"])
FN_LIGHT = 2

# The strike schedule, recomputed the way the core draws it: xorshift32 from
# the unset-seed start (CONFIG_PGM_FAULT_SEED=0), uniform into the row's
# closed gap range, armed on the first tick of every Instance.
GAP_MIN = int(ROW["fault_gap_min_usec"]) * SCALE
GAP_MAX = int(ROW["fault_gap_max_usec"]) * SCALE


def fault_first_gap_usec():
    x = 0x9E3779B9
    x ^= (x << 13) & 0xFFFFFFFF
    x ^= x >> 17
    x ^= (x << 5) & 0xFFFFFFFF
    return GAP_MIN + (x % int(GAP_MAX - GAP_MIN + 1))


GAP_UEC = fault_first_gap_usec()
LIGHT_START = FNS[1]["activation_duration_usec"] * SCALE / 1e6
LEAD_S = 1.0    # grant this far ahead of the strike: mid its strike window
SAFETY_S = 6.5  # probe + fn-0 claim + ARM must fit inside this before a strike
MAX_ATTEMPTS = 3


class LinkDrop(Exception):
    pass


def req(cap_op, fn, n, epoch=0):
    return build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                 op_request(cap_op, PAYLOAD, fn, SESSION, REQ_BASE + n,
                            instance_epoch=epoch),
                 comp_id=OP_REQUESTER_COMP)


def find_status(got, **match):
    out = []
    for t, kind, text, f, ln in got:
        if kind != "PAYLOAD_OPERATION_STATUS":
            continue
        if all(f.get(k) == v for k, v in match.items()):
            out.append((t, text, f))
    return out


def attach_capture(tag, timeout_s=20.0):
    """Open whatever node the board enumerated as and drain its backlog."""
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        found = sorted(glob.glob("/dev/cu.usbmodem*"))
        if found:
            bench_capture_base.PORT = found[-1]
            try:
                fd = open_port()
            except OSError:
                time.sleep(0.5)
                continue
            print("\n---- %s: attached %s ----" % (tag, bench_capture_base.PORT))
            cap = Capture(fd)
            cap.drain(1.0)
            return cap
        time.sleep(0.5)
    return None


def probe_epoch_clock(cap, n=1):
    """The epoch and the device clock, from a probe that answers on any
    address and runs nothing."""
    got = cap.step("probe: operation=NONE (epoch + device clock)",
                   [req(PROBE, 1, n)], 2.0)
    st = find_status(got, operation="NONE")
    if not st:
        return 0, 0.0, None
    return st[0][2]["current_epoch"], st[0][2]["result_time_usec"] / 1e6, st[0]


def stay_alive(cap, until_host):
    """Wait out the pre-shot interval in bounded slices, reading so the CDC
    queue never stalls and noticing a warm reboot the moment it lands."""
    while time.monotonic() < until_host:
        time.sleep(min(1.0, until_host - time.monotonic()))
        try:
            cap.rd.frames(time.monotonic() + 0.05)
        except OSError as exc:
            raise LinkDrop(str(exc))


def shot(cap, frames, seconds, slice_s=0.15):
    """Send, then collect in short bounded slices; a reboot mid-window costs
    only the silence after it."""
    got = []
    dropped = False
    deadline = time.monotonic() + seconds
    for fr in frames:
        try:
            cap.rd.send(fr)
        except OSError as exc:
            raise LinkDrop(str(exc))
    while time.monotonic() < deadline and not dropped:
        try:
            got.extend(cap._collect(min(deadline, time.monotonic() + slice_s)))
        except OSError as exc:
            dropped = True
            print("   link dropped (%s) at host +%.2f s"
                  % (exc, time.monotonic() - cap.t0))
    for t, kind, text, _f, _ln in got:
        print("  [%7.3f] %-26s %s" % (t, kind, text))
    return got, dropped


def main():
    print("# Bench capture - dropper row, fault image (FAILED + FAULT)")
    print("# image: build/teensy40-fault/zephyr/zephyr.hex (dropper, FAULT_PROFILE=2"
          " Fail-safe, seed 0, RESTART_INSTANCE_ONLY=y)")
    print("# build: west build -b teensy40 -d build/teensy40-fault --pristine=always"
          " -- -DCONFIG_PGM_PAYLOAD_DROPPER=y -DCONFIG_PGM_FAULT_PROFILE=2"
          " -DCONFIG_PGM_RESTART_INSTANCE_ONLY=y")
    print("# strike schedule: every Instance strikes %d us after its first tick"
          " (xorshift32 from 0x9E3779B9 into [%d, %d]); marker-light ACTIVATING"
          " window %.1f s; no STATUSTEXT on the fault path"
          % (GAP_UEC, GAP_MIN, GAP_MAX, LIGHT_START))
    totals = {"checks": 0, "failures": []}

    def claim(label, ok, detail=""):
        totals["checks"] += 1
        print("  %s %s%s" % ("PASS" if ok else "FAIL", label,
                             ("  -> " + str(detail)) if detail else ""))
        if not ok:
            totals["failures"].append(label)
        return ok

    cap = None
    result = None  # (got, dropped, epoch) once a shot was taken
    for attempt in range(1, MAX_ATTEMPTS + 1):
        cap = attach_capture("attempt %d" % attempt)
        if cap is None:
            break
        try:
            t_probe = time.monotonic()
            epoch, clock0, _st = probe_epoch_clock(cap, 1)
            if not epoch:
                print("   no probe answer (mid-cycle re-enumeration?); retrying")
                continue
            claim("probe answered REJECTED / UNSUPPORTED, naming the epoch to"
                  " adopt", _st[2]["stage"] == "REJECTED"
                  and _st[2]["result"] == "UNSUPPORTED" and epoch > 0,
                  _st[1])
            target = GAP_UEC / 1e6 * (int((clock0 + SAFETY_S) / (GAP_UEC / 1e6)) + 1)
            print("   epoch %d, device clock %.3f s; next strike due at device"
                  " %.3f s; grant planned %.3f s" % (epoch, clock0, target,
                                                     target - LEAD_S))
            got = cap.step("ACTIVATE naming function_id 0 (the INVALID_TARGET fix)",
                           [req(ACTIVATE, 0, 2)], 1.5)
            st = find_status(got, request_id=REQ_BASE + 2)
            claim("function_id 0 refused REJECTED / INVALID_TARGET on this image",
                  bool(st) and st[0][2]["stage"] == "REJECTED"
                  and st[0][2]["result"] == "INVALID_TARGET"
                  and st[0][2]["function_id"] == 0,
                  st[0][1] if st else "no status")
            got = cap.step("ARM marker light (fn 2)",
                           [req(ARM, FN_LIGHT, 3, epoch=epoch)], 1.5)
            st = find_status(got, request_id=REQ_BASE + 3)
            claim("the ARM completed SUCCESS, so the shot cannot be refused"
                  " for wrong state",
                  bool(st) and st[0][2]["stage"] == "COMPLETED"
                  and st[0][2]["result"] == "SUCCESS",
                  st[0][1] if st else "no status")
            stay_alive(cap, t_probe + (target - LEAD_S - clock0))
            print("=== SHOT: ACTIVATE marker light, %.1f s before the strike ==="
                  % LEAD_S)
            got, dropped = shot(cap, [req(ACTIVATE, FN_LIGHT, 4, epoch=epoch)],
                                LEAD_S + 3.0)
            result = (got, dropped, epoch)
            break
        except (LinkDrop, OSError) as exc:
            print("   attempt %d: link dropped before the shot (%s);"
                  " waiting for the next Instance" % (attempt, exc))
            continue

    if result is None:
        claim("reached a shot inside a strike window", False,
              "%d attempts, no straddle" % MAX_ATTEMPTS)
        if cap is not None:
            cap.checks, cap.failures = totals["checks"], totals["failures"]
            finish(cap)
        print("claims checked: %d, failures: %d %s"
              % (totals["checks"], len(totals["failures"]), totals["failures"]))
        sys.exit(1)

    got, dropped, epoch = result
    acc = find_status(got, request_id=REQ_BASE + 4, stage="ACCEPTED")
    exe = find_status(got, request_id=REQ_BASE + 4, stage="EXECUTING")
    rej = find_status(got, request_id=REQ_BASE + 4, stage="REJECTED")
    fail = find_status(got, request_id=REQ_BASE + 4, stage="FAILED")
    com = find_status(got, request_id=REQ_BASE + 4, stage="COMPLETED")
    lost = ("the reboot took the CDC buffer with it (warm-restart build:"
            " this capture needs CONFIG_PGM_RESTART_INSTANCE_ONLY=y)"
            if dropped and not fail else
            "strike fell outside the ACTIVATING window: reset and rerun"
            if com and not fail else "no FAILED status")
    claim("the run took the REJECTED-free path: ACCEPTED, then EXECUTING",
          bool(acc) and bool(exe) and not rej,
          "acc=%s exe=%s rej=%s" % (bool(acc), bool(exe),
                                    rej[0][1] if rej else "none"))
    claim("the strike ended the run FAILED / FAULT under its own key",
          bool(fail) and fail[0][2]["result"] == "FAULT", lost)
    if fail:
        print("   FAILED at device time %.3f s (grant %.3f s, lead %.3f s"
              " against the recomputed strike schedule)"
              % (fail[0][2]["result_time_usec"] / 1e6,
                 acc[0][2]["result_time_usec"] / 1e6 if acc else -1.0,
                 (fail[0][2]["result_time_usec"]
                  - (acc[0][2]["result_time_usec"] if acc else 0)) / 1e6))
    faulth = [r for r in only(got, "PAYLOAD_STATE")
              if r[3]["function_id"] == FN_LIGHT and r[3]["health"] == "FAULT"]
    claim("the state report carries health=FAULT", bool(faulth),
          ("first at device %.3f s"
           % (faulth[0][2]["observation_time_usec"] / 1e6)) if faulth else lost)
    inhib = [r for r in only(got, "PAYLOAD_INHIBIT") if r[3]["state"] == "FAULT"]
    claim("the fault record reports its state as FAULT (Fail-safe)",
          bool(inhib), inhib[0][1] if inhib else lost)

    # The Fail-safe consequence: the Instance restarted. On the instance-only
    # build the link never dropped and the probe answers the next epoch in
    # place; on the warm build the drop itself is the witness and the probe
    # runs after re-enumeration.
    try:
        if not dropped:
            epoch2, clock2, st2 = probe_epoch_clock(cap, 5)
        else:
            cap2 = attach_capture("post-reboot probe")
            if cap2 is None:
                epoch2, clock2, st2 = 0, 0.0, None
            else:
                epoch2, clock2, st2 = probe_epoch_clock(cap2, 5)
    except (LinkDrop, OSError):
        epoch2, clock2, st2 = 0, 0.0, None
    claim("the Fail-safe restarted the payload: the Instance epoch moved"
          " past %d" % epoch,
          bool(st2) and epoch2 > epoch,
          "epoch %d -> %d, device clock %.3f s" % (epoch, epoch2, clock2)
          if st2 else "no probe answer after the strike")

    tail_cap = cap
    tail_cap.checks, tail_cap.failures = totals["checks"], totals["failures"]
    finish(tail_cap)


if __name__ == "__main__":
    main()
