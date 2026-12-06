#!/usr/bin/env python3
"""Bomb row: the reference row whose wire surface must be UNCHANGED by this pass,
plus the two command results a Client reads and the Function that acts on its own.

Two modes, because the bomb row's store holds one unit and only a fresh boot
refills it (no Replenishment, and this build has no reboot path from the
connector):

  surface  probe refusal, stale-epoch refusal, FAILED and DENIED command results,
           the TIMESYNC field change, the whole message set, and the
           self-activation of `proximity` - which spends the one unit.
  cancel   arm command-detonate, ACTIVATE, and cancel it while the run is in
           flight - which spends the unit instead, so it wants its own boot.

Run it against the tip bomb image (make teensy40). Against an older image the
labelled claims fail by design: that is what bench_capture_before_pc.py exists
to record.

Usage: python3 bench_capture_bomb_pc.py [surface|cancel] [cancel_delay_ms]
"""
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture_base import (CLIENT_COMP, CLIENT_SYS, NAMES, OP_REQUESTER_COMP,
                                Capture, build, census, cmd_long, finish, header,
                                load_row, op_cancel, op_request, open_port, only,
                                timesync)

CMD = NAMES["COMMAND_LONG"]
MAV_CMD_REQUEST_MESSAGE = 512
MAV_CMD_SET_MESSAGE_INTERVAL = 511
ARM, ACTIVATE, PROBE = 15, 60, 0
SESSION = 1
REQ_BASE = int(time.time() * 1000) & 0x3FFFFFFF

ROW, FNS = load_row("bomb")
SCALE = ROW.get("bench_time_scale", 1.0) or 1.0
PAYLOAD = int(ROW["payload_id"])
FN_DETONATE, FN_PROXIMITY = 1, 2
SELF_DELAY = FNS[1]["self_activation_delay_usec"] * SCALE / 1e6
CANCEL_BOUND = FNS[0]["cancel_response_usec"] * SCALE / 1e6
STATE_ID = NAMES["PAYLOAD_STATE"]

# The set the prior pass recorded on this row (docs/evidence/generic-payload-manager/
# bench-capture-bomb.md, "Intended wire surface"), minus PAYLOAD_MEASUREMENT,
# which needs the safe separation window open and so only arrives after the
# self-activation.
PRIOR_SET = ["COMMAND_ACK", "HEARTBEAT", "PAYLOAD_CATALOGUE_STATUS", "PAYLOAD_INFO",
             "PAYLOAD_INHIBIT", "PAYLOAD_OPERATION_STATUS", "PAYLOAD_RESOURCE",
             "PAYLOAD_STATE", "TIMESYNC"]


def req(op, fn, n, epoch=0):
    # Operation frames go out from the component the requester fields name:
    # the change attribution on the wire rides the frame source.
    return build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                 op_request(op, PAYLOAD, fn, SESSION, REQ_BASE + n,
                            instance_epoch=epoch),
                 comp_id=OP_REQUESTER_COMP)


def cancel_frame(fn, n):
    return build(NAMES["PAYLOAD_OPERATION_CANCEL"],
                 op_cancel(PAYLOAD, fn, SESSION, REQ_BASE + n),
                 comp_id=OP_REQUESTER_COMP)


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


def probe_epoch(cap):
    got = cap.step("1. probe: operation=NONE, instance_epoch=0 - post-pass must "
                   "REFUSE it with UNSUPPORTED and still name the epoch",
                   [req(PROBE, FN_DETONATE, 1)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 1)
    epoch = st[0][2]["current_epoch"] if st else 0
    cap.check("probe answered REJECTED / UNSUPPORTED",
              bool(st) and st[0][2]["stage"] == "REJECTED"
              and st[0][2]["result"] == "UNSUPPORTED",
              "stage=%s result=%s" % (st[0][2]["stage"], st[0][2]["result"])
              if st else "no status")
    cap.check("the refusal named the current Instance epoch to adopt",
              epoch > 0, "current_instance_epoch=%d" % epoch)
    print("   adopted Instance epoch: %d" % epoch)
    return epoch


def stale_epoch(cap, epoch):
    got = cap.step("2a. ARM command-detonate naming Instance epoch 0",
                   [req(ARM, FN_DETONATE, 2, epoch=0)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 2)
    cap.check("epoch-0 request refused STALE_INSTANCE naming the current epoch",
              bool(st) and st[0][2]["result"] == "STALE_INSTANCE"
              and st[0][2]["current_epoch"] == epoch,
              "stage=%s result=%s redep=%d curep=%d"
              % (st[0][2]["stage"], st[0][2]["result"], st[0][2]["requested_epoch"],
                 st[0][2]["current_epoch"]) if st else "no status")
    cap.check("the staleness refusal executed nothing (no state report)",
              len(only(got, "PAYLOAD_STATE")) == 0,
              "%d state frame(s)" % len(only(got, "PAYLOAD_STATE")))
    got = cap.step("2b. the same ARM naming the adopted epoch %d" % epoch,
                   [req(ARM, FN_DETONATE, 3, epoch=epoch)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 3)
    cap.check("the same request is accepted once the Client names the adopted epoch",
              bool(st) and st[0][2]["stage"] == "COMPLETED"
              and st[0][2]["result"] == "SUCCESS",
              st[0][1] if st else "no status")


def command_results(cap):
    got = cap.step("3a. query naming a record that does not exist: REQUEST_MESSAGE "
                   "PAYLOAD_STATE, function selector 99 - must be FAILED (4)",
                   [request_message(STATE_ID, fn=99)], 1.5)
    acks = only(got, "COMMAND_ACK")
    near = ([r for r in only(got, "PAYLOAD_STATE") if abs(r[0] - acks[0][0]) < 0.06]
            if acks else [])
    cap.check("COMMAND_ACK result=FAILED (4) and nothing sent beside it",
              bool(acks) and acks[0][3]["result"] == 4 and len(near) == 0,
              acks[0][2] if acks else "no ack")

    got = cap.step("3b. query naming an inhibit record that does not exist: "
                   "REQUEST_MESSAGE PAYLOAD_INHIBIT, record selector 7",
                   [request_message(NAMES["PAYLOAD_INHIBIT"], rec=7)], 1.5)
    acks = only(got, "COMMAND_ACK")
    cap.check("a record selector that names nothing is FAILED (4) too",
              bool(acks) and acks[0][3]["result"] == 4,
              acks[0][2] if acks else "no ack")

    got = cap.step("3c. malformed parameter: SET_MESSAGE_INTERVAL PAYLOAD_STATE with "
                   "a fractional interval 100000.5 us - must be DENIED (2)",
                   [set_interval(STATE_ID, 100000.5, fn=FN_PROXIMITY)], 1.5)
    acks = only(got, "COMMAND_ACK")
    cap.check("COMMAND_ACK result=DENIED (2)",
              bool(acks) and acks[0][3]["result"] == 2,
              acks[0][2] if acks else "no ack")
    w = cap.watch("3d. a DENIED install changed nothing: no new 10 Hz stream "
                  "(1.5 s)", 1.5)
    n = len([r for r in only(w, "PAYLOAD_STATE")
             if r[3]["function_id"] == FN_PROXIMITY])
    cap.check("nothing was scheduled by the denied command",
              n <= 4, "%d state frame(s) in 1.5 s (a 10 Hz rule would be ~15)" % n)


def timesync_fields(cap):
    got = cap.step("4a. TIMESYNC tc1=0 from the bench Client id (sys 1 comp 0): "
                   "the reply must name its requester",
                   [build(NAMES["TIMESYNC"], timesync(0, 0x1234))], 1.2)
    ts = only(got, "TIMESYNC")
    for t, kind, text, f, ln in ts:
        print("   reply wire length %d bytes; target_system=%d target_component=%d; %s"
              % (ln, f["target"][0], f["target"][1], text))
    cap.check("the reply echoes the request ts1 into tc1 and names the requester "
              "system",
              bool(ts) and ts[0][3]["tc1"] == 0x1234
              and ts[0][3]["target"] == (CLIENT_SYS, CLIENT_COMP),
              "tc1=%d target=%s" % (ts[0][3]["tc1"], ts[0][3]["target"])
              if ts else "no reply")
    got = cap.step("4b. TIMESYNC tc1=0 from sys 1 comp 17: the reply must name "
                   "that component too",
                   [build(NAMES["TIMESYNC"], timesync(0, 0x4321), comp_id=17)],
                   1.2)
    ts = only(got, "TIMESYNC")
    cap.check("the requester component round-trips",
              bool(ts) and ts[0][3]["target"] == (CLIENT_SYS, 17),
              "target=%s, wire length %d"
              % (ts[0][3]["target"], ts[0][4]) if ts else "no reply")


def surface(cap):
    got = cap.step("5. one-shot pulls that make up the wire surface a Client reads: "
                   "info, catalogue status, state, resource, inhibit, measurement",
                   [request_message(NAMES["PAYLOAD_INFO"]),
                    request_message(NAMES["PAYLOAD_CATALOGUE_STATUS"]),
                    request_message(STATE_ID, fn=FN_DETONATE),
                    request_message(NAMES["PAYLOAD_RESOURCE"]),
                    request_message(NAMES["PAYLOAD_INHIBIT"]),
                    request_message(NAMES["PAYLOAD_MEASUREMENT"])], 2.5)
    cap.check("the one-shot pulls answered (catalogue status, info, state, "
              "resource, inhibit all on the wire)",
              all(len(only(got, k)) > 0 for k in
                  ("PAYLOAD_INFO", "PAYLOAD_CATALOGUE_STATUS", "PAYLOAD_STATE",
                   "PAYLOAD_RESOURCE", "PAYLOAD_INHIBIT")),
              {k: len(only(got, k)) for k in
               ("PAYLOAD_INFO", "PAYLOAD_CATALOGUE_STATUS", "PAYLOAD_STATE",
                "PAYLOAD_RESOURCE", "PAYLOAD_INHIBIT")})


def self_activation(cap, epoch):
    armed_from = len(cap.master)
    cap.step("6a. ARM proximity (the row's SELF_ACTIVATING Function)",
             [req(ARM, FN_PROXIMITY, 4, epoch=epoch)], 1.5)
    got = cap.watch("6b. no operation request at all for %.1f s - past the row's "
                    "%.0f s self_activation_delay" % (SELF_DELAY + 2.0, SELF_DELAY),
                    SELF_DELAY + 2.0)
    prox = [r for r in only(cap.master[armed_from:], "PAYLOAD_STATE")
            if r[3]["function_id"] == FN_PROXIMITY]
    states = [r[3]["act"] for r in prox]
    print("   states seen for fn %d with no request: %s" % (FN_PROXIMITY, states))
    self_made = [r for r in prox if r[3]["act"] in ("ACTIVATING", "COMPLETED")]
    cap.check("the armed Function changed with NO operation request",
              len(self_made) > 0, "no unrequested state change on fn %d" % FN_PROXIMITY)
    if self_made:
        first = self_made[0]
        cap.check("the unrequested change names the Function as its cause, not the "
                  "client (change_source=FUNCTION, change requester 0/0)",
                  first[3]["change_source"] == "FUNCTION"
                  and first[3]["change_requester"] == (0, 0),
                  "change_source=%s chg_req=%s"
                  % (first[3]["change_source"], first[3]["change_requester"]))
        arm_t = prox[0][3]["observation_time_usec"] if prox else 0
        span = (first[3]["observation_time_usec"] - arm_t) / 1e6
        cap.check("the detection wait is the number on the row (%.0f s)" % SELF_DELAY,
                  SELF_DELAY - 0.2 <= span <= SELF_DELAY + 1.0,
                  "%.3f s from the arm report to the unrequested change" % span)
        res = [r for r in only(cap.master[armed_from:], "PAYLOAD_RESOURCE")
               if r[3]["function_id"] == FN_PROXIMITY]
        cap.check("the act spent the store and reported the pool beside it",
                  len(res) > 0 and res[-1][3]["remaining"] == 0,
                  "%d resource frame(s)" % len(res))
        got = cap.step("6c. the window the act opened is real: pull the countdown "
                       "measurement",
                       [request_message(NAMES["PAYLOAD_MEASUREMENT"])], 1.5)
        cap.check("PAYLOAD_MEASUREMENT is now on the wire",
                  len(only(got, "PAYLOAD_MEASUREMENT")) > 0,
                  "%d measurement frame(s)"
                  % len(only(got, "PAYLOAD_MEASUREMENT")))


def cancellation(cap, epoch, delay_ms):
    cap.step("C1. ARM command-detonate (the only Function on a shipped row that "
             "declares cancel_response_usec: %d ms)" % int(CANCEL_BOUND * 1000),
             [req(ARM, FN_DETONATE, 5, epoch=epoch)], 1.5)
    request = req(ACTIVATE, FN_DETONATE, 6, epoch=epoch)
    cancel = cancel_frame(FN_DETONATE, 6)
    mark = len(cap.master)
    if delay_ms <= 0:
        cap.step("C2. ACTIVATE and PAYLOAD_OPERATION_CANCEL in ONE host write "
                 "(the zero-duration row closes the run on the first tick strictly "
                 "later than the grant, so the cancel must be processed in the same "
                 "device millisecond as the request to land first)",
                 [request, cancel], 1.0, burst=True)
    else:
        cap.step("C2. ACTIVATE", [request], 0.2)
        cap.step("C2b. PAYLOAD_OPERATION_CANCEL, %d ms later" % delay_ms,
                 [cancel], 0.8)
    grant = find_status(cap.master[mark:], request_id=REQ_BASE + 6)
    cap.check("the Activation was granted EXECUTING (this row's duration is 0)",
              bool(grant) and grant[0][2]["stage"] == "EXECUTING",
              grant[0][1] if grant else "no grant")
    cap.watch("C3. let the exchange finish (2 s)", 2.0)
    mine = find_status(cap.master[mark:], request_id=REQ_BASE + 6)
    stages = [m[2]["stage"] for m in mine]
    print("   every stage this key ever got: %s" % stages)
    cap.check("CANCELLING appeared for that key", "CANCELLING" in stages,
              "stages: %s" % stages)
    cap.check("CANCELLED appeared for that key", "CANCELLED" in stages,
              "stages: %s" % stages)
    cap.check("COMPLETED never appeared for that key", "COMPLETED" not in stages,
              "stages: %s" % stages)
    canc = [m for m in mine if m[2]["stage"] in ("CANCELLING", "CANCELLED")]
    cap.check("the cancel answers carried the cancel's own request_time",
              bool(canc) and all(m[2]["cancel_time_usec"] != 0 for m in canc),
              "cancel_time_usec=%s" % [m[2]["cancel_time_usec"] for m in canc])
    if grant and canc:
        span = (canc[-1][2]["result_time_usec"]
                - grant[0][2]["result_time_usec"]) / 1e6
        print("   grant to CANCELLED: %.3f s on the device clock (declared cancel "
              "bound %.1f s)" % (span, CANCEL_BOUND))
    st = [r for r in only(cap.master[mark:], "PAYLOAD_STATE")]
    print("   state reports during the cancel exchange: %s"
          % [(r[3]["function_id"], r[3]["act"], r[3]["change_source"]) for r in st])


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "surface"
    delay_ms = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    if mode not in ("surface", "cancel"):
        raise SystemExit(__doc__)
    fd = open_port()
    cap = Capture(fd)
    header("Bench capture - bomb row (reference row), payload protocol conformance",
           "build/teensy40/zephyr/zephyr.hex (default payload type, fault profile "
           "off, signing off, bench time scale 100 percent)",
           "make teensy40 && teensy_loader_cli --mcu=imxrt1062 -v -w "
           "build/teensy40/zephyr/zephyr.hex",
           ROW, FNS, row="bomb")
    print("# mode: %s%s" % (mode, "" if mode == "surface"
                            else " (cancel delay %d ms)" % delay_ms))
    cap.drain(1.0)

    epoch = probe_epoch(cap)
    if mode == "surface":
        stale_epoch(cap, epoch)
        command_results(cap)
        timesync_fields(cap)
        surface(cap)
        self_activation(cap, epoch)
    else:
        cancellation(cap, epoch, delay_ms)

    kinds = census(cap.master)
    print("\n=== wire surface over this run ===")
    print("   kinds seen: %s" % dict(sorted(kinds.items())))
    if mode == "surface":
        cap.check("the message set is the set the prior capture recorded for this "
                  "row (no kind added, none of the intended kinds missing)",
                  all(k in kinds for k in PRIOR_SET)
                  and "PAYLOAD_MEASUREMENT" in kinds,
                  "missing: %s, extra: %s"
                  % ([k for k in PRIOR_SET + ["PAYLOAD_MEASUREMENT"]
                     if k not in kinds],
                     sorted(set(kinds) - set(PRIOR_SET + ["PAYLOAD_MEASUREMENT"]))))
    cap.check("no new message kind appeared: STATUSTEXT only if a rule was suspended",
              set(kinds) <= set(PRIOR_SET + ["PAYLOAD_MEASUREMENT", "STATUSTEXT"]),
              "extra kinds: %s" % sorted(set(kinds)
                                         - set(PRIOR_SET + ["PAYLOAD_MEASUREMENT",
                                                            "STATUSTEXT"])))
    finish(cap)
    sys.stdout.flush()
    return 0


if __name__ == "__main__":
    main()
