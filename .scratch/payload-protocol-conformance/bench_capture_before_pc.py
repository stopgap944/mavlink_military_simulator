#!/usr/bin/env python3
"""BEFORE capture: the same harness against the image that was already on the
board, so the contrast this pass is about is recorded from the Client's side.

The board could not be reflashed during this sitting - the Teensy program
button is needed and macOS soft reboot is not implemented for
teensy_loader_cli - so this is the pre-pass image: the reference bomb row
before the payload protocol conformance pass. Nothing here proves the pass; it
proves the harness reads real frames, and it pins what a Client saw beforehand.

The predictions below are the four the pass is supposed to change, plus the
two command results ticket 02 and ticket 13 attribute to this pass. Each is
checked; a failed prediction is a finding, not a clean log.

The store on this board is spent (one unit, no Replenishment, no reboot since
it was fired), so no Activation can start and the safe separation window is
closed: PAYLOAD_MEASUREMENT has nothing to report.

Usage: python3 bench_capture_before_pc.py > bench-capture-before-prepass.log 2>&1
"""
import os
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture_base import (CLIENT_COMP, CLIENT_SYS, NAMES, Capture, build,
                                census, cmd_long, finish, gaps, header,
                                load_row, median, op_cancel, op_request,
                                open_port, only, timesync)

CMD = NAMES["COMMAND_LONG"]
MAV_CMD_REQUEST_MESSAGE = 512
MAV_CMD_SET_MESSAGE_INTERVAL = 511
ARM, ACTIVATE, DEACTIVATE, PROBE = 15, 60, 85, 0
SESSION = 1
REQ_BASE = int(time.time() * 1000) & 0x3FFFFFFF

ROW, FNS = load_row("bomb")
PAYLOAD = int(ROW["payload_id"])
FN_DETONATE, FN_PROXIMITY, FN_ABSENT = 1, 2, 3
STATE_ID = NAMES["PAYLOAD_STATE"]
SELF_DELAY = FNS[1]["self_activation_delay_usec"] / 1e6


def req(op, fn, n, epoch=0):
    return build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                 op_request(op, PAYLOAD, fn, SESSION, REQ_BASE + n,
                            instance_epoch=epoch))


def set_interval(msg_id, interval, fn=0, rec=0, pl=0, p6=float("nan")):
    return build(CMD, cmd_long(MAV_CMD_SET_MESSAGE_INTERVAL, msg_id, interval,
                               pl, fn, rec, p6))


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


def predict(cap, claim, ok, detail=""):
    return cap.check("PREDICTION " + claim, ok, detail)


def main():
    fd = open_port()
    cap = Capture(fd)
    header("Bench capture BEFORE this pass - pre-pass image on the board",
           "pre-pass image, already flashed when this sitting started; not "
           "rebuilt here (no button press available)",
           "would have been: teensy_loader_cli --mcu=imxrt1062 -v -w "
           "build/teensy40/zephyr/zephyr.hex",
           ROW, FNS, row="bomb")
    cap.drain(1.0)

    # ---- B1 which row is this ----
    got = cap.step("B1. enumerate: PAYLOAD_INFO wildcard",
                   [request_message(NAMES["PAYLOAD_INFO"])], 1.5)
    infos = only(got, "PAYLOAD_INFO")
    cap.check("the board presents the bomb row: payload %d, two SINGLE Functions"
              % PAYLOAD,
              len(infos) == 2 and infos[0][3]["payload_id"] == PAYLOAD
              and all(i[3]["pattern"] == 15 for i in infos),
              ", ".join("fn %d pat %d %r" % (i[3]["function_id"], i[3]["pattern"],
                                             i[3]["labels"][1]) for i in infos))

    # ---- B2 the epoch probe, as a Client sends it ----
    got = cap.step("B2. probe: operation=NONE, instance_epoch=0",
                   [req(PROBE, FN_DETONATE, 1)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 1)
    epoch = st[0][2]["current_epoch"] if st else 0
    cap.check("the probe was answered at all, under the request's own key",
              bool(st) and st[0][2]["operation"] == "NONE",
              st[0][1] if st else "no status")
    predict(cap, "pre-pass answers the probe COMPLETED / SUCCESS rather than "
                 "refusing it",
            bool(st) and st[0][2]["stage"] == "COMPLETED"
            and st[0][2]["result"] == "SUCCESS",
            "saw stage=%s result=%s" % (st[0][2]["stage"], st[0][2]["result"])
            if st else "no status")
    cap.check("the answer carried a current Instance epoch to adopt",
              epoch > 0, "current_instance_epoch=%d" % epoch)
    print("   adopted Instance epoch: %d" % epoch)

    # ---- B3 epoch 0 and a bogus epoch, on a Function ----
    got = cap.step("B3a. ARM proximity naming Instance epoch 0",
                   [req(ARM, FN_PROXIMITY, 2, epoch=0)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 2)
    predict(cap, "pre-pass accepts a request naming epoch 0 rather than "
                 "refusing STALE_INSTANCE",
            bool(st) and st[0][2]["result"] != "STALE_INSTANCE",
            "saw stage=%s result=%s, redep=%d curep=%d"
            % (st[0][2]["stage"], st[0][2]["result"], st[0][2]["requested_epoch"],
               st[0][2]["current_epoch"]) if st else "no status")

    got = cap.step("B3b. ARM proximity naming a bogus epoch 999999 "
                   "(post-pass must refuse this STALE_INSTANCE)",
                   [req(ARM, FN_PROXIMITY, 3, epoch=999999)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 3)
    predict(cap, "pre-pass accepts a non-matching epoch too (no epoch check "
                 "on the reference image)",
            bool(st) and st[0][2]["result"] != "STALE_INSTANCE",
            "saw stage=%s result=%s" % (st[0][2]["stage"], st[0][2]["result"])
            if st else "no status")

    # ---- B3c the self-activation the row advertises but never performs ----
    got = cap.watch("B3c. no request at all for %.0f s - past the row's %.0f s "
                    "self_activation_delay on proximity"
                    % (SELF_DELAY + 1.5, SELF_DELAY), SELF_DELAY + 1.5)
    light = [r for r in only(got, "PAYLOAD_STATE")
             if r[3]["function_id"] == FN_PROXIMITY]
    all_states = [r for r in only(cap.master, "PAYLOAD_STATE")
                  if r[3]["function_id"] == FN_PROXIMITY]
    cap.check("PAYLOAD_STATE on the reference image reports change_source even "
              "for a change a request caused - and it reads UNKNOWN",
              bool(light) and light[0][3]["change_source"] == "UNKNOWN",
              "change_source=%s chg_req=%s" % (light[0][3]["change_source"],
                                               light[0][3]["change_requester"]))
    predict(cap, "the SELF_ACTIVATING proximity Function armed %.0f s ago does not "
                 "act on its own on the reference image" % SELF_DELAY,
            bool(all_states) and all(r[3]["act"] == "ARMED" for r in all_states)
            and "ACTIVATING" not in [r[3]["act"] for r in all_states],
            "states seen for fn %d since the arm: %s"
            % (FN_PROXIMITY, sorted(set(r[3]["act"] for r in all_states))))

    # ---- B4 the two command results this pass adds ----
    got = cap.step("B4a. query naming a Function that does not exist: "
                   "REQUEST_MESSAGE PAYLOAD_STATE, function selector 99",
                   [request_message(STATE_ID, fn=99)], 1.5)
    acks = only(got, "COMMAND_ACK")
    # A reply to a pull leaves in the same batch as its acknowledgement, so only
    # a state report within a few tens of ms of the ACK can be the query's
    # answer; the rest of the window is the renewal duty's own background copy.
    near = ([r for r in only(got, "PAYLOAD_STATE")
             if abs(r[0] - acks[0][0]) < 0.06] if acks else [])
    cap.check("the query got exactly one COMMAND_ACK and no report beside it "
              "(a state report within 60 ms of the ACK would be its answer)",
              len(acks) == 1 and len(near) == 0,
              "%s, %d state frame(s) beside it, %d renewal(s) in the window"
              % (acks[0][2] if acks else "no ack", len(near),
                 len(only(got, "PAYLOAD_STATE"))))
    predict(cap, "pre-pass answers a query naming what does not exist with "
                 "ACCEPTED (result 0), not FAILED (result 4)",
            bool(acks) and acks[0][3]["result"] != 4,
            "saw result=%d" % acks[0][3]["result"] if acks else "no ack")

    got = cap.step("B4b. malformed parameter: SET_MESSAGE_INTERVAL PAYLOAD_STATE "
                   "with a fractional interval 100000.5 us",
                   [set_interval(STATE_ID, 100000.5, fn=FN_PROXIMITY)], 1.5)
    acks = only(got, "COMMAND_ACK")
    predict(cap, "pre-pass accepts a fractional interval (truncates it), not "
                 "DENIED (result 2)",
            bool(acks) and acks[0][3]["result"] != 2,
            "saw result=%d" % acks[0][3]["result"] if acks else "no ack")
    cap.step("B4c. remove the rule the fractional install may have left "
             "(interval -1)",
             [set_interval(STATE_ID, -1, fn=FN_PROXIMITY)], 1.2)

    # ---- B5 TIMESYNC: is the reply addressed to anyone? ----
    got = cap.step("B5a. TIMESYNC tc1=0 from the bench Client id (sys 1 comp 0)",
                   [build(NAMES["TIMESYNC"], timesync(0, 0x1234))], 1.2)
    ts = only(got, "TIMESYNC")
    for t, kind, text, f, ln in ts:
        print("   reply wire length %d bytes; target_system=%d target_component=%d; %s"
              % (ln, f["target"][0], f["target"][1], text))
    predict(cap, "pre-pass TIMESYNC carries no target_system/target_component: "
                 "the reply is 16 bytes or less of tc1+ts1 and names nobody",
            bool(ts) and ts[0][4] <= 16 and ts[0][3]["target"] == (0, 0),
            "wire length %d, target=%s" % (ts[0][4], ts[0][3]["target"])
            if ts else "no reply")
    got = cap.step("B5b. TIMESYNC tc1=0 from a different requester component "
                   "(sys 1 comp 17) - the reply must name it post-pass",
                   [build(NAMES["TIMESYNC"], timesync(0, 0x4321), comp_id=17)],
                   1.2)
    ts = only(got, "TIMESYNC")
    predict(cap, "pre-pass does not name the requester component either",
            bool(ts) and ts[0][3]["target"] == (0, 0),
            "wire length %d, target=%s" % (ts[0][4], ts[0][3]["target"])
            if ts else "no reply")

    # ---- B6 the cancel exchange, on a store that cannot run ----
    got = cap.step("B6a. ACTIVATE command-detonate with the store spent",
                   [req(ACTIVATE, FN_DETONATE, 4, epoch=epoch)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 4)
    cap.check("the spent store refuses the Activation with WRONG_STATE beside "
              "the exhausted pool",
              bool(st) and st[0][2]["result"] == "WRONG_STATE"
              and len(only(got, "PAYLOAD_RESOURCE")) > 0,
              st[0][1] if st else "no status")
    got = cap.step("B6b. PAYLOAD_OPERATION_CANCEL for a request that already "
                   "finished (the record's own key)",
                   [build(NAMES["PAYLOAD_OPERATION_CANCEL"],
                          op_cancel(PAYLOAD, FN_PROXIMITY, SESSION, REQ_BASE + 2))],
                   1.5)
    st = find_status(got, request_id=REQ_BASE + 2)
    cap.check("a cancel of a finished request replays the recorded stage and "
              "echoes the cancel time",
              bool(st) and st[0][2]["stage"] in ("COMPLETED", "REJECTED")
              and st[0][2]["cancel_time_usec"] != 0,
              st[0][1] if st else "no status")
    cap.step("B6c. PAYLOAD_OPERATION_CANCEL for a request that never existed",
             [build(NAMES["PAYLOAD_OPERATION_CANCEL"],
                    op_cancel(PAYLOAD, FN_PROXIMITY, SESSION, REQ_BASE + 900))],
             1.2)
    cap.step("B6d. an operation request for a Function this row does not have "
             "(fn 3) - must be silence, and the harness must show silence",
             [req(ACTIVATE, FN_ABSENT, 5, epoch=epoch)], 1.2)

    # ---- B7 the wire surface as a whole, and what is absent ----
    cap.step("B7. one-shot pulls for the rest of the intended surface: catalogue "
             "status, resource, inhibit, measurement",
             [request_message(NAMES["PAYLOAD_CATALOGUE_STATUS"]),
              request_message(NAMES["PAYLOAD_RESOURCE"]),
              request_message(NAMES["PAYLOAD_INHIBIT"]),
              request_message(NAMES["PAYLOAD_MEASUREMENT"])], 2.5)

    kinds = census(cap.master)
    print("\n=== B8. what a Client sees on this image ===")
    print("   kinds seen: %s" % dict(sorted(kinds.items())))
    stages = sorted(set(f["stage"] for _t, k, _x, f, _l in cap.master
                        if k == "PAYLOAD_OPERATION_STATUS"))
    print("   operation stages seen: %s" % stages)
    predict(cap, "no CANCELLING stage appears anywhere on the reference image",
            "CANCELLING" not in stages, "stages seen: %s" % stages)
    predict(cap, "no STATUSTEXT appears anywhere on the reference image",
            "STATUSTEXT" not in kinds, "kinds: %s" % sorted(kinds))
    cap.check("the reference image still streams the reports a Client reads "
              "(state, resource, inhibit, info, catalogue, ack, heartbeat, "
              "operation status, timesync)",
              all(k in kinds for k in ("HEARTBEAT", "COMMAND_ACK", "TIMESYNC",
                                       "PAYLOAD_INFO", "PAYLOAD_STATE",
                                       "PAYLOAD_RESOURCE", "PAYLOAD_INHIBIT",
                                       "PAYLOAD_CATALOGUE_STATUS",
                                       "PAYLOAD_OPERATION_STATUS")),
              "missing: %s" % [k for k in ("HEARTBEAT", "COMMAND_ACK", "TIMESYNC",
                                            "PAYLOAD_INFO", "PAYLOAD_STATE",
                                            "PAYLOAD_RESOURCE", "PAYLOAD_INHIBIT",
                                            "PAYLOAD_CATALOGUE_STATUS",
                                            "PAYLOAD_OPERATION_STATUS")
                               if k not in kinds])
    cap.check("PAYLOAD_MEASUREMENT is absent because the spent store cannot open "
              "the safe separation window it measures",
              "PAYLOAD_MEASUREMENT" not in kinds,
              "seen %d time(s)" % kinds.get("PAYLOAD_MEASUREMENT", 0))

    finish(cap)
    sys.stdout.flush()
    return 0


if __name__ == "__main__":
    main()
