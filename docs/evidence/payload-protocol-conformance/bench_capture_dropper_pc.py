#!/usr/bin/env python3
"""Dropper row: what the new timings, the refusals and the record rules look
like on the wire, as one Client receives them.

Run against the dropper image (CONFIG_PGM_PAYLOAD_DROPPER=y) at bench time
scale 1.0, so every device-truth wait here is real: the marker light takes 2 s
to strike and 1.5 s to go out, the grab hook 0.75 s to close, and the Safe
separation window 2 s after each Activation.

Every claim is checked against the numbers on the payload table row itself
(load_row() reads pm_config_dropper out of lib/payload_manager/payload_manager.c),
not against numbers invented here. The script only captures: it changes nothing.

Usage: python3 bench_capture_dropper_pc.py > bench-capture-dropper-runA.log 2>&1
Exit code 0 = every labelled claim was seen on the wire.
"""
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture_base import (CLIENT_SYS, NAMES, OP_REQUESTER_COMP,
                                Capture, build, census, cmd_long, finish, gaps,
                                header, load_row, median, op_cancel, op_request,
                                open_port, only)

CMD = NAMES["COMMAND_LONG"]
MAV_CMD_REQUEST_MESSAGE = 512
MAV_CMD_SET_MESSAGE_INTERVAL = 511
ARM, ACTIVATE, DEACTIVATE, PROBE = 15, 60, 85, 0
SESSION = 1
REQ_BASE = int(time.time() * 1000) & 0x3FFFFFFF

ROW, FNS = load_row("dropper")
SCALE = ROW.get("bench_time_scale", 1.0) or 1.0
PAYLOAD = int(ROW["payload_id"])
FN_RELEASE, FN_LIGHT, FN_GRAPPLE = 1, 2, 3
LIGHT_START = FNS[1]["activation_duration_usec"] * SCALE / 1e6
LIGHT_STOP = FNS[1]["stop_duration_usec"] * SCALE / 1e6
GRAPPLE_RUN = FNS[2]["activation_duration_usec"] * SCALE / 1e6
SEPARATION = ROW["safe_separation_duration_usec"] * SCALE / 1e6
BUDGET = int(ROW["bench_link_periodic_budget_fps"])
INVENTORY = int(ROW["bench_link_max_wildcard_inventory"])

# The rule the run installs first: PAYLOAD_STATE for one Function at 400 ms.
RULE_INTERVAL_US = 400000


def req(cap_op, fn, n, epoch=0):
    # Operation frames go out from the component the requester fields name:
    # the change attribution on the wire rides the frame source.
    return build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                 op_request(cap_op, PAYLOAD, fn, SESSION, REQ_BASE + n,
                            instance_epoch=epoch),
                 comp_id=OP_REQUESTER_COMP)


def set_interval(msg_id, interval, fn=0, rec=0, pl=0):
    return build(CMD, cmd_long(MAV_CMD_SET_MESSAGE_INTERVAL, msg_id,
                               interval, pl, fn, rec, float("nan")))


def request_message(msg_id, fn=0, rec=0, pl=0):
    # A query fixes parameters 5 and 6 at zero; only SET_MESSAGE_INTERVAL may
    # leave 6 at NaN. Sending NaN here is refused, not read as zero.
    return build(CMD, cmd_long(MAV_CMD_REQUEST_MESSAGE, msg_id, pl, fn, rec,
                               0.0))


def find_status(got, **match):
    out = []
    for t, kind, text, f, ln in got:
        if kind != "PAYLOAD_OPERATION_STATUS":
            continue
        if all(f.get(k) == v for k, v in match.items()):
            out.append((t, text, f))
    return out


def main():
    fd = open_port()
    cap = Capture(fd)
    header("Bench capture - dropper row, payload protocol conformance",
           "build/teensy40-dropper/zephyr/zephyr.hex (CONFIG_PGM_PAYLOAD_DROPPER=y,"
           " fault profile off, signing off)",
           "west build -b teensy40 -d build/teensy40-dropper --pristine=always"
           " -- -DCONFIG_PGM_PAYLOAD_DROPPER=y",
           ROW, FNS, row="dropper")
    print("# marker light: start %.1f s, stop %.1f s; grapple run %.2f s; "
          "separation %.1f s; budget %d fps at inventory %d"
          % (LIGHT_START, LIGHT_STOP, GRAPPLE_RUN, SEPARATION, BUDGET, INVENTORY))
    cap.drain(1.0)

    # ---- 1. the epoch probe: a refusal that still names the epoch ----
    got = cap.step("1. probe: operation=NONE, instance_epoch=0 (client knows no epoch)",
                   [req(PROBE, FN_RELEASE, 1)], 1.5)
    st = find_status(got, operation="NONE")
    epoch = st[0][2]["current_epoch"] if st else 0
    cap.check("probe answered REJECTED / UNSUPPORTED",
              bool(st) and st[0][2]["stage"] == "REJECTED"
              and st[0][2]["result"] == "UNSUPPORTED",
              st[0][1] if st else "no status")
    cap.check("refusal still carried the current Instance epoch",
              bool(st) and epoch > 0 and st[0][2]["requested_epoch"] == 0,
              "requested 0, current %d" % epoch)
    cap.check("probe ran nothing: no state, resource or inhibit beside the refusal",
              len(only(got, "PAYLOAD_STATE")) == 0
              and len(only(got, "PAYLOAD_RESOURCE")) == 0
              and len(only(got, "PAYLOAD_INHIBIT")) == 0,
              "%d state / %d resource / %d inhibit"
              % (len(only(got, "PAYLOAD_STATE")), len(only(got, "PAYLOAD_RESOURCE")),
                 len(only(got, "PAYLOAD_INHIBIT"))))
    print("   adopted Instance epoch: %d" % epoch)

    # ---- 2. a request naming epoch 0 is stale; the adopted epoch is accepted ----
    got = cap.step("2a. ARM grapple naming Instance epoch 0",
                   [req(ARM, FN_GRAPPLE, 2, epoch=0)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 2)
    cap.check("epoch-0 request refused STALE_INSTANCE naming the current epoch",
              bool(st) and st[0][2]["stage"] == "REJECTED"
              and st[0][2]["result"] == "STALE_INSTANCE"
              and st[0][2]["current_epoch"] == epoch,
              st[0][1] if st else "no status")
    cap.check("staleness ran nothing: grapple stayed DISARMED",
              len(only(got, "PAYLOAD_STATE")) == 0,
              "%d state frame(s)" % len(only(got, "PAYLOAD_STATE")))

    got = cap.step("2b. same ARM grapple naming the adopted epoch %d" % epoch,
                   [req(ARM, FN_GRAPPLE, 3, epoch=epoch)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 3)
    cap.check("the same request is ACCEPTED once the Client names the adopted epoch",
              bool(st) and st[0][2]["stage"] == "COMPLETED"
              and st[0][2]["result"] == "SUCCESS",
              st[0][1] if st else "no status")
    s = [r for r in only(got, "PAYLOAD_STATE") if r[3]["function_id"] == FN_GRAPPLE]
    cap.check("the accepted ARM moved the Function it addressed",
              bool(s) and s[0][3]["act"] == "ARMED"
              and s[0][3]["change_source"] == "REQUEST"
              and s[0][3]["change_requester"] == (CLIENT_SYS, OP_REQUESTER_COMP),
              s[0][3]["act"] + " chg=" + s[0][3]["change_source"] if s else "no state")

    # ---- 2c. a function_id of 0 is refused, not ignored ----
    # Processing Order step 6: INVALID_TARGET for payload_id or function_id 0.
    got = cap.step("2c. ACTIVATE naming function_id 0",
                   [req(ACTIVATE, 0, 12, epoch=epoch)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 12)
    cap.check("function_id 0 refused REJECTED / INVALID_TARGET",
              bool(st) and st[0][2]["stage"] == "REJECTED"
              and st[0][2]["result"] == "INVALID_TARGET",
              st[0][1] if st else "no status")
    cap.check("the refusal echoed the 0 back and ran nothing",
              bool(st) and st[0][2]["function_id"] == 0
              and len(only(got, "PAYLOAD_STATE")) == 0
              and len(only(got, "PAYLOAD_RESOURCE")) == 0
              and len(only(got, "PAYLOAD_INHIBIT")) == 0,
              "%d state / %d resource / %d inhibit beside the refusal"
              % (len(only(got, "PAYLOAD_STATE")), len(only(got, "PAYLOAD_RESOURCE")),
                 len(only(got, "PAYLOAD_INHIBIT"))))

    # ---- 3. stream rules: overlap resolves to one copy, over-subscription refuses ----
    cap.step("3a. install rule A: PAYLOAD_STATE fn 2 at 400 ms",
             [set_interval(NAMES["PAYLOAD_STATE"], RULE_INTERVAL_US, fn=FN_LIGHT)],
             1.0)
    w1 = cap.watch("3b. measure rule A alone (5 s)", 5.0)
    n1 = len([r for r in only(w1, "PAYLOAD_STATE")
              if r[3]["function_id"] == FN_LIGHT])
    g1 = gaps([r[0] for r in only(w1, "PAYLOAD_STATE")
               if r[3]["function_id"] == FN_LIGHT])
    print("   rule A alone: %d PAYLOAD_STATE fn %d in %.1f s, median gap %.3f s"
          % (n1, FN_LIGHT, 5.0, median(g1)))

    # 800 ms keeps the wildcard inside the row's 6 fps budget: three Functions
    # at 1.25 fps, fn 2 shared with rule A (which keeps its 400 ms). At the old
    # 400 ms the wildcard alone would cost 7.5 fps and be refused outright.
    cap.step("3c. install rule B: PAYLOAD_STATE wildcard Function at 800 ms "
             "(overlaps A on fn 2)",
             [set_interval(NAMES["PAYLOAD_STATE"], 800000, fn=0)], 1.0)
    w2 = cap.watch("3d. measure A+B together (5 s)", 5.0)
    n2 = len([r for r in only(w2, "PAYLOAD_STATE")
              if r[3]["function_id"] == FN_LIGHT])
    g2 = gaps([r[0] for r in only(w2, "PAYLOAD_STATE")
               if r[3]["function_id"] == FN_LIGHT])
    print("   overlapping rules: %d PAYLOAD_STATE fn %d in %.1f s, "
          "median gap %.3f s, min gap %.3f s"
          % (n2, FN_LIGHT, 5.0, median(g2), min(g2) if g2 else 0.0))
    by_fn = {}
    for r in only(w2, "PAYLOAD_STATE"):
        by_fn[r[3]["function_id"]] = by_fn.get(r[3]["function_id"], 0) + 1
    print("   PAYLOAD_STATE copies per Function in that window: %s"
          % dict(sorted(by_fn.items())))
    cap.check("overlapping rules still give fn 2 one copy per interval, not two",
              n1 >= 5 and abs(n2 - n1) <= 2 and (not g2 or min(g2) > 0.2),
              "%d vs %d copies, min gap %.3f s" % (n2, n1, min(g2) if g2 else 0.0))

    greedy = 1000  # one Function at 1 ms: 1000 fps against the row's budget
    got = cap.step("3e. over-subscribe: install PAYLOAD_STATE fn 1 at 1 ms",
                   [set_interval(NAMES["PAYLOAD_STATE"], greedy, fn=FN_RELEASE)],
                   1.5)
    acks = [r for r in only(got, "COMMAND_ACK")]
    cap.check("over-subscribed install answered MAV_RESULT_TEMPORARILY_REJECTED",
              bool(acks) and acks[-1][3]["result"] == 1,
              acks[-1][2] if acks else "no ack")
    w3 = cap.watch("3f. the rules already installed still work after the refusal (3 s)",
                   3.0)
    n3 = len([r for r in only(w3, "PAYLOAD_STATE")
              if r[3]["function_id"] == FN_LIGHT])
    exp3 = 3.0 * 1e6 / RULE_INTERVAL_US
    cap.check("rule A kept streaming after the refusal",
              n3 >= exp3 - 3 and n3 <= exp3 + 2,
              "%d copies in 3 s, expected about %.0f" % (n3, exp3))
    cap.step("3g. remove the three rules (interval -1)",
             [set_interval(NAMES["PAYLOAD_STATE"], -1, fn=FN_LIGHT),
              set_interval(NAMES["PAYLOAD_STATE"], -1, fn=0),
              set_interval(NAMES["PAYLOAD_STATE"], -1, fn=FN_RELEASE)], 1.2)
    w4 = cap.watch("3h. nothing streams after the removal (1.5 s)", 1.5)
    cap.check("removal stopped the schedule",
              len([r for r in only(w4, "PAYLOAD_STATE")
                   if r[3]["function_id"] == FN_LIGHT]) <= 1,
              "%d copy(ies)" % len([r for r in only(w4, "PAYLOAD_STATE")
                                    if r[3]["function_id"] == FN_LIGHT]))

    # ---- 4. a lost final status, recovered by repeating the request ----
    cap.step("4a. ARM release (fn 1)", [req(ARM, FN_RELEASE, 4, epoch=epoch)], 1.5)
    got = cap.step("4b. ACTIVATE release (one item from the pool)",
                   [req(ACTIVATE, FN_RELEASE, 5, epoch=epoch)], 1.5)
    fin = find_status(got, request_id=REQ_BASE + 5, stage="COMPLETED")
    rec_time = fin[0][2]["result_time_usec"] if fin else 0
    res = only(got, "PAYLOAD_RESOURCE")
    cap.check("release ran to COMPLETED / SUCCESS",
              bool(fin), fin[0][1] if fin else "no completion")

    cap.watch("4c. let the reply go and wait (1.5 s) - the Client 'lost' it", 1.5)
    got = cap.step("4d. REPEAT the identical request (same requester, session, "
                   "request id, operation)",
                   [req(ACTIVATE, FN_RELEASE, 5, epoch=epoch)], 1.5)
    reps = find_status(got)
    cap.check("the repeat replayed the recorded status: exactly one, COMPLETED / SUCCESS",
              len(reps) == 1 and reps[0][2]["stage"] == "COMPLETED"
              and reps[0][2]["result"] == "SUCCESS",
              "%d status frame(s): %s" % (len(reps), [r[1] for r in reps]))
    cap.check("the replay carried the recorded result time, not the arrival time",
              bool(reps) and reps[0][2]["result_time_usec"] == rec_time and rec_time != 0,
              "recorded %d us, replay %d us"
              % (rec_time, reps[0][2]["result_time_usec"] if reps else -1))
    cap.check("no duplicate pair: no EXECUTING and no pool report on the repeat",
              not find_status(got, stage="EXECUTING")
              and not only(got, "PAYLOAD_RESOURCE"),
              "%d resource frame(s)" % len(only(got, "PAYLOAD_RESOURCE")))

    # ---- 5. the CONTINUOUS Function: marker light ----
    cap.watch("5a. wait the Safe separation window out (%.1f s)" % (SEPARATION + 0.5),
              SEPARATION + 0.5)
    cap.step("5b. ARM marker light (fn 2)", [req(ARM, FN_LIGHT, 6, epoch=epoch)], 1.5)
    mark_from = len(cap.master)
    got = cap.step("5c. ACTIVATE marker light: ACCEPTED, EXECUTING, then COMPLETED "
                   "at ACTIVE", [req(ACTIVATE, FN_LIGHT, 7, epoch=epoch)],
                   LIGHT_START + 1.0)
    acc = find_status(got, request_id=REQ_BASE + 7, stage="ACCEPTED")
    exe = find_status(got, request_id=REQ_BASE + 7, stage="EXECUTING")
    com = find_status(got, request_id=REQ_BASE + 7, stage="COMPLETED")
    cap.check("the start grant read ACCEPTED / UNKNOWN",
              bool(acc) and acc[0][2]["result"] == "UNKNOWN",
              acc[0][1] if acc else "no ACCEPTED")
    cap.check("EXECUTING / UNKNOWN followed on a later tick",
              bool(exe) and bool(acc) and exe[0][2]["result_time_usec"]
              > acc[0][2]["result_time_usec"]
              and exe[0][2]["result"] == "UNKNOWN",
              exe[0][1] if exe else "no EXECUTING")
    cap.check("the start completed with COMPLETED / SUCCESS",
              bool(com) and com[0][2]["result"] == "SUCCESS",
              com[0][1] if com else "no completion")
    if acc and com:
        dev_span = (com[0][2]["result_time_usec"] - acc[0][2]["result_time_usec"]) / 1e6
        host_span = com[0][0] - acc[0][0]
        cap.check("grant-to-completion matches the row's activation_duration_usec "
                  "(%.1f s)" % LIGHT_START,
                  LIGHT_START <= dev_span <= LIGHT_START + 0.4
                  and LIGHT_START <= host_span <= LIGHT_START + 0.4,
                  "device clock %.3f s, host arrival %.3f s (100 ms device tick)"
                  % (dev_span, host_span))
    act_states = [r for r in only(got, "PAYLOAD_STATE")
                  if r[3]["function_id"] == FN_LIGHT]
    cap.check("the Function reached ACTIVE at the end of the start",
              bool(act_states) and act_states[-1][3]["act"] == "ACTIVE",
              act_states[-1][3]["act"] if act_states else "no state")

    w5 = cap.watch("5d. ACTIVE held with no request at all (3 s)", 3.0)
    held = [r for r in only(w5, "PAYLOAD_STATE")
            if r[3]["function_id"] == FN_LIGHT]
    acts = sorted(set(r[3]["act"] for r in held))
    print("   ACTIVE held: %d PAYLOAD_STATE fn %d in 3 s, states seen %s, gaps %s"
          % (len(held), FN_LIGHT, acts, gaps([r[0] for r in held])))
    cap.check("ACTIVE persisted across the window (renewal duty, nothing else)",
              len(held) >= 4 and acts == ["ACTIVE"], "%s" % acts)

    got = cap.step("5e. DEACTIVATE marker light: EXECUTING while the device puts it out",
                   [req(DEACTIVATE, FN_LIGHT, 8, epoch=epoch)], 0.6)
    stop_exe = find_status(got, request_id=REQ_BASE + 8, stage="EXECUTING")
    st = [r for r in only(got, "PAYLOAD_STATE") if r[3]["function_id"] == FN_LIGHT]
    cap.check("the stop was accepted as EXECUTING / UNKNOWN, not completed on arrival",
              bool(stop_exe) and stop_exe[0][2]["result"] == "UNKNOWN",
              stop_exe[0][1] if stop_exe else "no EXECUTING")
    cap.check("the Function showed DEACTIVATING while stopping",
              bool(st) and st[-1][3]["act"] == "DEACTIVATING",
              st[-1][3]["act"] if st else "no state")
    w6 = cap.watch("5f. the device answers the stop after its own %.1f s" % LIGHT_STOP,
                   LIGHT_STOP + 1.0)
    stop_com = find_status(w6, request_id=REQ_BASE + 8, stage="COMPLETED")
    st2 = [r for r in only(w6, "PAYLOAD_STATE") if r[3]["function_id"] == FN_LIGHT]
    if stop_exe and stop_com:
        dev_span = (stop_com[0][2]["result_time_usec"]
                    - stop_exe[0][2]["result_time_usec"]) / 1e6
        cap.check("the stop completed once the row's stop_duration_usec had run (%.1f s)"
                  % LIGHT_STOP,
                  LIGHT_STOP - 0.15 <= dev_span <= LIGHT_STOP + 0.4,
                  "device clock %.3f s between EXECUTING and COMPLETED" % dev_span)
    cap.check("the stopped light landed ARMED (it stays armed)",
              bool(st2) and st2[-1][3]["act"] == "ARMED",
              st2[-1][3]["act"] if st2 else "no state")
    phase = cap.master[mark_from:]
    cap.check("a CONTINUOUS Function draws no resource: no PAYLOAD_RESOURCE anywhere "
              "in the marker-light phase",
              len(only(phase, "PAYLOAD_RESOURCE")) == 0,
              "%d resource frame(s) in the phase"
              % len(only(phase, "PAYLOAD_RESOURCE")))

    # ---- 6. the INDEFINITE Function: grapple repeats, and never completes ----
    grapple = []
    for n in (9, 10):
        got = cap.step("6.%d ACTIVATE grapple (fn 3), row run %.2f s"
                       % (n - 8, GRAPPLE_RUN),
                       [req(ACTIVATE, FN_GRAPPLE, n, epoch=epoch)], GRAPPLE_RUN + 0.6)
        a = find_status(got, request_id=REQ_BASE + n, stage="ACCEPTED")
        c = find_status(got, request_id=REQ_BASE + n, stage="COMPLETED")
        if a and c:
            span = (c[0][2]["result_time_usec"] - a[0][2]["result_time_usec"]) / 1e6
            grapple.append(span)
            print("   run %d: ACCEPTED %s -> COMPLETED %s, device clock %.3f s"
                  % (n - 8, a[0][1].split("stage=")[0], c[0][1].split("stage=")[0], span))
        cap.check("grapple run %d completed with SUCCESS" % (n - 8),
                  bool(c) and c[0][2]["result"] == "SUCCESS",
                  c[0][1] if c else "no completion")
    cap.check("two repeatable SUCCESS answers from the same INDEFINITE Function",
              len(grapple) == 2 and all(GRAPPLE_RUN - 0.15 <= s <= GRAPPLE_RUN + 0.4
                                        for s in grapple),
              "device-clock run lengths: %s" % ["%.3f" % s for s in grapple])
    grapple_states = [r for r in only(cap.master, "PAYLOAD_STATE")
                      if r[3]["function_id"] == FN_GRAPPLE]
    cap.check("the INDEFINITE Function never reported the COMPLETED lifecycle state",
              all(r[3]["act"] != "COMPLETED" for r in grapple_states),
              "states seen for fn %d: %s"
              % (FN_GRAPPLE, sorted(set(r[3]["act"] for r in grapple_states))))

    # ---- 7. cancellation on this row ----
    cap.step("7a. ACTIVATE marker light again (2 s start), 0.4 s in we send the cancel",
             [req(ACTIVATE, FN_LIGHT, 11, epoch=epoch)], 0.4)
    got = cap.step("7b. PAYLOAD_OPERATION_CANCEL for that request",
                   [build(NAMES["PAYLOAD_OPERATION_CANCEL"],
                          op_cancel(PAYLOAD, FN_LIGHT, SESSION, REQ_BASE + 11),
                          comp_id=OP_REQUESTER_COMP)], 0.8)
    cst = find_status(got, request_id=REQ_BASE + 11)
    cap.check("a cancel of this row's Function is refused UNSUPPORTED at the "
              "request's current stage (no dropper Function declares "
              "cancel_response_usec)",
              bool(cst) and cst[0][2]["result"] == "UNSUPPORTED"
              and cst[0][2]["stage"] in ("ACCEPTED", "EXECUTING"),
              cst[0][1] if cst else "no status")
    cap.check("the refusal echoed the cancel's own request_time",
              bool(cst) and cst[0][2]["cancel_time_usec"] != 0,
              "cancel_time_usec=%d" % (cst[0][2]["cancel_time_usec"] if cst else -1))
    w7 = cap.watch("7c. the refused run carries on to its own outcome (2.5 s)", 2.5)
    cap.check("the run the cancel could not stop completed with SUCCESS",
              bool(find_status(w7, request_id=REQ_BASE + 11, stage="COMPLETED")),
              "no completion")
    cap.check("no CANCELLING or CANCELLED stage appeared for that key on this row",
              not find_status(got, stage="CANCELLING")
              and not find_status(w7, stage="CANCELLED"),
              "")

    # ---- 8. STATUSTEXT ----
    kinds = census(cap.master)
    print("\n=== 8. STATUSTEXT over the whole run ===")
    print("   kinds seen: %s" % dict(sorted(kinds.items())))
    print("   STATUSTEXT: %s" % ("seen" if "STATUSTEXT" in kinds
                                 else "never seen - the schedule never went short of "
                                      "capacity, so no rule was suspended or resumed"))

    finish(cap)
    sys.stdout.flush()
    return 0


if __name__ == "__main__":
    main()
