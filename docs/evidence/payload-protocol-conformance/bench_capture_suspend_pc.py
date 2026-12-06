#!/usr/bin/env python3
"""Dropper row: one installed Stream rule that gets SUSPENDED and then
RESUMED, each with its STATUSTEXT - the ticket 12 outcome, told as runA's
wire log actually showed it.

Run against a dropper-row board (CONFIG_PGM_PAYLOAD_DROPPER=y): the row
carries a 6 fps periodic budget and a 500 ms default PAYLOAD_STATE stream.
The trigger is the row's own arithmetic: two 400 ms rules cost 5 fps and
fit; a third rule installed at interval 0 is accepted (the install-time
check charges it at its own zero interval, not at the default it resolves
to) and schedules at the 500 ms default. The capacity pass runs at the end
of the same poll that handled the command, so the over-budget load is found
at once: the newest rule - fn 1's - is suspended, and the WARNING STATUSTEXT
rides the install's own ACK batch (runA: both at 9.305 s) rather than
arriving a tick later where a watch window would see it. Removing fn 3 lets
the schedule fit again on the removal's own poll and the rule resumes with
an INFO one riding that ACK (both at 12.819 s). So both STATUSTEXTs are
asserted against the whole capture, ordered against their commands' ACKs,
not inside a watch window. The rate limit is 1 s, so the removal waits
behind a window longer than that.

The board under test is the fault-capable dropper build (profile 2,
CONFIG_PGM_RESTART_INSTANCE_ONLY=y): a strike mid-capture raises a burst of
health=FAULT change frames - emitted for every function, dark rules
included - and restarts the Instance on the spot: epoch +1, link alive,
installed rules (the suspended one included) surviving, which is why runA's
resume still fired after the 104 -> 105 restart. Fault-change frames are
excluded from every schedule count here; the dark interval is measured
between the WARNING and the INFO timestamps on the whole capture.

Every claim is checked against the numbers on the payload table row itself
(load_row() reads pm_config_dropper), not against numbers invented here.
The script only captures: it changes nothing beyond the rules it installs
and removes.

Usage: python3 bench_capture_suspend_pc.py > bench-capture-suspend-runB.log 2>&1
Exit code 0 = every labelled claim was seen on the wire.
"""
import re
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture_base import (NAMES, OP_REQUESTER_COMP, TABLE_SRC,
                                Capture, build, cmd_long, finish, gaps,
                                header, load_row, median, op_request,
                                open_port, only)

CMD = NAMES["COMMAND_LONG"]
MAV_CMD_SET_MESSAGE_INTERVAL = 511
ARM, ACTIVATE, PROBE = 15, 60, 0
SESSION = 1
REQ_BASE = int(time.monotonic() * 1000) & 0x3FFFFFFF

ROW, FNS = load_row("dropper")
PAYLOAD = int(ROW["payload_id"])
FN_RELEASE, FN_LIGHT, FN_GRAPPLE = 1, 2, 3
BUDGET = int(ROW["bench_link_periodic_budget_fps"])
RULE_INTERVAL_US = 400000     # 2.5 fps each; two of them cost 5 fps
# The restored default the third rule will hit, parsed out of the row source
# (load_row() skips the designator-initialised array).
_m = re.search(r"\[PM_STREAM_STATE\]\s*=\s*([0-9]+)", open(TABLE_SRC).read())
DEFAULT_STATE_UEC = int(_m.group(1)) if _m else 0

# The two STATUSTEXTs the core emits (payload_manager.c,
# emit_capacity_status_text): exact text, severity tells the two apart.
SUSPEND_TEXT = "payload stream rule suspended"   # MAV_SEVERITY_WARNING = 4
RESUME_TEXT = "payload stream rule resumed"      # MAV_SEVERITY_INFO = 6
SEV_WARNING, SEV_INFO = 4, 6


def req(cap_op, fn, n, epoch=0):
    return build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                 op_request(cap_op, PAYLOAD, fn, SESSION, REQ_BASE + n,
                            instance_epoch=epoch),
                 comp_id=OP_REQUESTER_COMP)


def set_interval(msg_id, interval, fn=0, rec=0, pl=0):
    return build(CMD, cmd_long(MAV_CMD_SET_MESSAGE_INTERVAL, msg_id,
                               interval, pl, fn, rec, float("nan")))


def find_status(got, **match):
    out = []
    for t, kind, text, f, ln in got:
        if kind != "PAYLOAD_OPERATION_STATUS":
            continue
        if all(f.get(k) == v for k, v in match.items()):
            out.append((t, text, f))
    return out


def ack_accepted(got):
    acks = [r for r in only(got, "COMMAND_ACK")]
    return bool(acks) and acks[-1][3]["result"] == 0  # MAV_RESULT_ACCEPTED


def texts(got, severity):
    return [r for r in only(got, "STATUSTEXT") if r[3]["severity"] == severity
            and r[3]["text"].startswith("payload stream rule")]


def states_for(got, fn):
    return [r for r in only(got, "PAYLOAD_STATE") if r[3]["function_id"] == fn]


def sched_states(got, fn):
    """PAYLOAD_STATE frames of fn that are scheduled stream reports. The
    fault path emits a change frame for every function - a dark, suspended
    rule included - so FAULT/UNAVAILABLE frames say nothing about what the
    schedule is doing and are excluded."""
    return [r for r in states_for(got, fn)
            if r[3]["health"] != "FAULT" and r[3]["avail"] != "UNAVAILABLE"]


def sched_states_between(got, fn, t0, t1):
    return [r for r in sched_states(got, fn) if t0 < r[0] < t1]


def main():
    fd = open_port()
    cap = Capture(fd)
    header("Bench capture - dropper row, suspend/resume on the short-capacity build",
           "expects build/teensy40-suspend/zephyr/zephyr.hex (dropper, fault"
           " profile off, signing off). The suspension arithmetic lives in the"
           " row, not in the build, so the fault-capable build answers the same"
           " way; tell the two apart by the log, not by this line: a fresh plain"
           " boot reports epoch 1 and no FAULT frame, a fault build has been"
           " striking and restarting for as long as it has been powered",
           "west build -b teensy40 -d build/teensy40-suspend --pristine=always --"
           " -DCONFIG_PGM_PAYLOAD_DROPPER=y",
           ROW, FNS, row="dropper")
    print("# trigger arithmetic: two %d ms rules cost %.1f fps against the"
          " row's %d fps budget; the interval-0 install then restores the"
          " %d ms default (%.1f fps), and the same poll's capacity pass"
          " suspends the newest rule"
          % (RULE_INTERVAL_US, 2 * 1e6 / RULE_INTERVAL_US, BUDGET,
             DEFAULT_STATE_UEC, 1e6 / DEFAULT_STATE_UEC))
    cap.drain(1.0)

    # ---- 1. the probe, and the fix on this image: function_id 0 refused ----
    got = cap.step("1. probe: operation=NONE (adopts the epoch)",
                   [req(PROBE, 1, 1)], 1.5)
    st = find_status(got, operation="NONE")
    epoch = st[0][2]["current_epoch"] if st else 0
    cap.check("probe answered REJECTED / UNSUPPORTED naming the epoch",
              bool(st) and st[0][2]["stage"] == "REJECTED"
              and st[0][2]["result"] == "UNSUPPORTED" and epoch > 0,
              st[0][1] if st else "no status")

    got = cap.step("2. ACTIVATE naming function_id 0 (the INVALID_TARGET fix)",
                   [req(ACTIVATE, 0, 2)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 2)
    cap.check("function_id 0 refused REJECTED / INVALID_TARGET on this image",
              bool(st) and st[0][2]["stage"] == "REJECTED"
              and st[0][2]["result"] == "INVALID_TARGET"
              and st[0][2]["function_id"] == 0
              and not only(got, "PAYLOAD_STATE"),
              st[0][1] if st else "no status")

    # ---- 3. the stream load: two 400 ms rules, inside the budget ----
    got = cap.step("3a. install rule A: PAYLOAD_STATE fn 2 at 400 ms",
                   [set_interval(NAMES["PAYLOAD_STATE"], RULE_INTERVAL_US,
                                 fn=FN_LIGHT)], 1.0)
    cap.check("rule A accepted (2.5 fps fits the %d fps budget)" % BUDGET,
              ack_accepted(got),
              only(got, "COMMAND_ACK")[-1][1] if only(got, "COMMAND_ACK")
              else "no ack")
    got = cap.step("3b. install rule B: PAYLOAD_STATE fn 3 at 400 ms",
                   [set_interval(NAMES["PAYLOAD_STATE"], RULE_INTERVAL_US,
                                 fn=FN_GRAPPLE)], 1.0)
    cap.check("rule B accepted too (5.0 fps total, still inside the budget)",
              ack_accepted(got),
              only(got, "COMMAND_ACK")[-1][1] if only(got, "COMMAND_ACK")
              else "no ack")
    w1 = cap.watch("3c. both rules stream, no capacity pressure yet (3 s)", 3.0)
    n1, m1 = len(sched_states(w1, FN_LIGHT)), len(sched_states(w1, FN_GRAPPLE))
    cap.check("both rules stream (each >= 5 copies in 3 s)",
              n1 >= 5 and m1 >= 5 and not texts(w1, SEV_WARNING)
              and not texts(w1, SEV_INFO),
              "fn2=%d fn3=%d, %d capacity STATUSTEXT"
              % (n1, m1, len(texts(w1, SEV_WARNING) + texts(w1, SEV_INFO))))

    # ---- 4. the tip-over: interval-0 install, unchecked, then suspension ----
    got = cap.step("4a. install fn 1 at interval 0 (restore default, unchecked)",
                   [set_interval(NAMES["PAYLOAD_STATE"], 0, fn=FN_RELEASE)], 1.0)
    cap.check("the interval-0 install is ACCEPTED: the check charges it at"
              " its own 0 interval, not at the %d ms default"
              % DEFAULT_STATE_UEC,
              ack_accepted(got),
              only(got, "COMMAND_ACK")[-1][1] if only(got, "COMMAND_ACK")
              else "no ack")
    t_tip = only(got, "COMMAND_ACK")[-1][0] if only(got, "COMMAND_ACK") else 0.0
    w2 = cap.watch("4b. the same poll's capacity pass suspends the newest"
                   " rule (2.5 s)", 2.5)
    susp = [r for r in texts(cap.master, SEV_WARNING) if r[0] >= t_tip]
    t_warn = susp[0][0] if susp else None
    cap.check("suspension STATUSTEXT: severity WARNING (4), text %r - it"
              " rides the install's own ACK batch, because the capacity pass"
              " runs at the end of the poll that took the command"
              % SUSPEND_TEXT,
              bool(susp) and susp[0][3]["text"] == SUSPEND_TEXT,
              "%r at %.3f s, install ack %.3f s" % (susp[0][3]["text"],
                                                    t_warn, t_tip)
              if susp else "no WARNING capacity STATUSTEXT")
    print("   fn 2 gaps while fn 1 is dark: %s s" % gaps(
        [r[0] for r in sched_states(w2, FN_LIGHT)]))

    # ---- 5. the resume: make room, the suspended rule comes back ----
    got = cap.step("5a. remove rule B (fn 3, interval -1): room again",
                   [set_interval(NAMES["PAYLOAD_STATE"], -1, fn=FN_GRAPPLE)],
                   1.0)
    cap.check("the removal accepted", ack_accepted(got),
              only(got, "COMMAND_ACK")[-1][1] if only(got, "COMMAND_ACK")
              else "no ack")
    t_room = only(got, "COMMAND_ACK")[-1][0] if only(got, "COMMAND_ACK") else 0.0
    w3 = cap.watch("5b. the removal's capacity pass resumes fn 1 (2.5 s)", 2.5)
    res = [r for r in texts(cap.master, SEV_INFO)
           if t_warn is not None and r[0] > t_warn and r[0] >= t_room]
    t_info = res[0][0] if res else None
    cap.check("resume STATUSTEXT: severity INFO (6), text %r - it rides the"
              " removal's own ACK batch" % RESUME_TEXT,
              bool(res) and res[0][3]["text"] == RESUME_TEXT,
              "%r at %.3f s, removal ack %.3f s" % (res[0][3]["text"],
                                                    t_info, t_room)
              if res else "no INFO capacity STATUSTEXT")
    if t_info is not None:
        d1 = sched_states_between(cap.master, FN_RELEASE, t_warn, t_info)
        d2 = sched_states_between(cap.master, FN_LIGHT, t_warn, t_info)
        d3 = sched_states_between(cap.master, FN_GRAPPLE, t_warn, t_info)
        cap.check("the suspended rule scheduled nothing between the WARNING"
                  " and the INFO while fn 2 and fn 3 kept streaming"
                  " (fault-change frames excluded: the device emits them"
                  " from dark rules too)",
                  not d1 and len(d2) >= 4 and len(d3) >= 4,
                  "dark for %.3f s: fn1=%d fn2=%d fn3=%d scheduled frame(s)"
                  % (t_info - t_warn, len(d1), len(d2), len(d3)))
    else:
        cap.check("the suspended rule scheduled nothing between the WARNING"
                  " and the INFO", False, "no INFO to measure against")
    k3 = sched_states(w3, FN_RELEASE)
    n3 = len(sched_states(w3, FN_LIGHT))
    m3 = len(sched_states(w3, FN_GRAPPLE))
    cap.check("the resumed rule streams again at its default (~500 ms) while"
              " fn 2 continues and fn 3 has stopped",
              len(k3) >= 3 and n3 >= 4 and m3 <= 1,
              "fn1=%d fn2=%d fn3=%d" % (len(k3), n3, m3))
    if len(k3) >= 2:
        print("   fn 1 gaps after resume (default stream): %s s, median %.3f s"
              % (gaps([r[0] for r in k3]),
                 median(gaps([r[0] for r in k3]))))

    # ---- 6. clean up: take the remaining rules off the schedule ----
    got = cap.step("6a. remove the remaining rules (fn 2, fn 1)",
                   [set_interval(NAMES["PAYLOAD_STATE"], -1, fn=FN_LIGHT),
                    set_interval(NAMES["PAYLOAD_STATE"], -1, fn=FN_RELEASE)],
                   1.0)
    cap.check("both removals accepted", ack_accepted(got),
              only(got, "COMMAND_ACK")[-1][1] if only(got, "COMMAND_ACK")
              else "no ack")
    ep_live = max(max([r[3]["instance_epoch"]
                       for r in sched_states(cap.master, fn)], default=epoch)
                  for fn in (FN_RELEASE, FN_LIGHT, FN_GRAPPLE))
    w4 = cap.watch("6b. nothing streams after the removal (1.5 s)", 1.5)
    quiet = [r for r in only(w4, "PAYLOAD_STATE")
             if r[3]["health"] != "FAULT" and r[3]["avail"] != "UNAVAILABLE"
             and r[3]["instance_epoch"] == ep_live]
    cap.check("the schedule is quiet again (fault-change frames and a"
              " restart's fresh-epoch reports excluded)",
              not quiet,
              "%d state frame(s) of the live epoch after the removal"
              % len(quiet))

    finish(cap)


if __name__ == "__main__":
    main()
