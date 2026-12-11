#!/usr/bin/env python3
"""Bench probe for the pull semantics of issues #1 and #2.

The Bench Client only pulls wildcards, so these selector-space exchanges
never reached the wire. Each probe sends one COMMAND_LONG and watches the
answer; every frame and every verdict is recorded as events.jsonl in the
client-sim evidence format under a freshly stamped run directory.

    #1  a PAYLOAD_RESOURCE pull naming a foreign resource_id answers the
        pool, not FAILED; a SET_MESSAGE_INTERVAL rule tuple naming the
        same foreign id stays FAILED (the deviation is pull-only).
    #2  a PAYLOAD_INHIBIT pull naming a defined but unraised record is
        the empty ACCEPTED answer; FAILED is reserved for an undefined id.
"""
import json
import os
import sys
import time

REPO = "/Users/user/Documents/evan_projects/teensy_mavlink"
sys.path.insert(0, os.path.join(REPO, "client_simulator", "src"))
import serial  # noqa: E402
from bench_client import mavlink_military as mav  # noqa: E402

PORT = "/dev/cu.usbmodem2101"
BAUD = 115200
CLIENT = (1, 1)
DEV = (2, 190)
DRAIN_USEC = 400_000

PROBE_ROOT = os.path.join(REPO, "docs", "evidence", "client-sim")


class Recorder:
    def __init__(self, path):
        self.path = path
        self.seq = 0
        self.lines = []

    def log(self, direction, name, fields, msg=None):
        self.seq += 1
        row = {"seq": self.seq, "t_usec": int(time.time() * 1e6),
               "dir": direction, "msg": name, "key": None,
               "fields": fields}
        if msg is not None and hasattr(msg, "get_hex"):
            row["hex"] = msg.get_hex()
        self.lines.append(row)


def drain(rec, label, usec=DRAIN_USEC):
    """Collect what arrives for usec; return counts by kind and the ACK."""
    kinds, ack = {}, None
    unread = 0
    ser = rec.ser
    deadline = time.time() + usec / 1e6
    while time.time() < deadline:
        raw = ser.read(256)
        if not raw:
            continue
        for byte in raw:
            try:
                msg = parser.parse_char(bytes([byte]))
            except mav.MAVError:
                # Junk bytes — the unread-bytes class of #38. Drop the byte,
                # keep the parser and the stream.
                unread += 1
                continue
            if msg is None:
                continue
            name = msg.get_type()
            kinds[name] = kinds.get(name, 0) + 1
            fields = dict(msg.to_dict())
            fields.pop("mavpackettype", None)
            rec.log("rx", name, fields, msg)
            if name == "COMMAND_ACK":
                ack = fields
    if unread:
        rec.log("rx", "UNREAD", {"bytes": unread})
    return kinds, ack


def request_message(rec, message_id, record_selector):
    rec.log("tx", "COMMAND_LONG", {
        "command": "REQUEST_MESSAGE", "param1": message_id,
        "param4": record_selector}, None)
    ser.write(mav.MAVLink_command_long_message(
        target_system=DEV[0], target_component=DEV[1],
        command=mav.MAV_CMD_REQUEST_MESSAGE, confirmation=0,
        param1=float(message_id), param2=0.0, param3=0.0,
        param4=float(record_selector), param5=0.0, param6=0.0,
        param7=0.0).pack(link))


def set_interval(rec, message_id, interval, record_selector):
    rec.log("tx", "COMMAND_LONG", {
        "command": "SET_MESSAGE_INTERVAL", "param1": message_id,
        "param2": interval, "param5": record_selector}, None)
    ser.write(mav.MAVLink_command_long_message(
        target_system=DEV[0], target_component=DEV[1],
        command=mav.MAV_CMD_SET_MESSAGE_INTERVAL, confirmation=0,
        param1=float(message_id), param2=float(interval), param3=0.0,
        param4=0.0, param5=float(record_selector), param6=0.0,
        param7=0.0).pack(link))


def probe(rec, name, expect, sent, kinds, ack):
    result = ack["result"] if ack else None
    verdict = "PASS" if result == expect["ack"] else "FAIL"
    if "reports" in expect:
        got = kinds.get(expect["report_kind"], 0)
        if not expect["reports"](got):
            verdict = "FAIL"
    rec.log("probe", name, {
        "expect": json.dumps({k: v.__name__ if callable(v) else v
                              for k, v in expect.items()}),
        "ack_result": result,
        "counts": kinds,
        "verdict": verdict})
    print("%-46s ack=%-2d %s" % (name, result if result is not None else -1,
                                 verdict))
    return verdict


ACCEPTED, FAILED = mav.MAV_RESULT_ACCEPTED, mav.MAV_RESULT_FAILED

stamp = time.strftime("%Y-%m-%dT%H-%M-%SZ", time.gmtime())
run_dir = os.path.join(PROBE_ROOT, stamp)
os.makedirs(run_dir)
rec = Recorder(run_dir)
ser = serial.Serial(PORT, BAUD)
rec.ser = ser
link = mav.MAVLink(None, srcSystem=CLIENT[0], srcComponent=CLIENT[1])
parser = mav.MAVLink(None)

drain(rec, "open backlog", 600_000)

verdicts = []

# Baseline: the wildcard pool pull answers (behaviour #1 did not change).
request_message(rec, mav.MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 0)
verdicts.append(probe(rec, "pull RESOURCE wildcard",
                      {"ack": ACCEPTED, "report_kind": "PAYLOAD_RESOURCE",
                       "reports": lambda n: n >= 1},
                      "wildcard", *drain(rec, "wildcard resource")))

# #1: a foreign resource_id still answers the pool.
request_message(rec, mav.MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 9)
verdicts.append(probe(rec, "pull RESOURCE foreign id 9 (issue 1)",
                      {"ack": ACCEPTED, "report_kind": "PAYLOAD_RESOURCE",
                       "reports": lambda n: n >= 1},
                      "foreign", *drain(rec, "foreign resource")))

# #1 confirmed half: the interval command keeps FAILED for the foreign id.
set_interval(rec, mav.MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 500000, 9)
verdicts.append(probe(rec, "set interval RESOURCE foreign id 9 FAILED",
                      {"ack": FAILED}, "interval foreign",
                      *drain(rec, "interval foreign")))
set_interval(rec, mav.MAVLINK_MSG_ID_PAYLOAD_RESOURCE, -1, 9)
verdicts.append(probe(rec, "remove interval foreign id 9 accepted",
                      {"ack": ACCEPTED}, "interval remove",
                      *drain(rec, "interval remove")))

# #2: a defined record that holds nothing is the empty ACCEPTED answer.
# The fault record is defined and never raised on this build (faults off).
request_message(rec, mav.MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 3)
verdicts.append(probe(rec, "pull INHIBIT unraised fault (issue 2)",
                      {"ack": ACCEPTED, "report_kind": "PAYLOAD_INHIBIT",
                       "reports": lambda n: n == 0},
                      "fault", *drain(rec, "fault inhibit")))

request_message(rec, mav.MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 2)
verdicts.append(probe(rec, "pull INHIBIT link-loss accepted (issue 2)",
                      {"ack": ACCEPTED}, "link loss",
                      *drain(rec, "linkloss inhibit")))

# FAILED stays reserved for an id this manager never defined.
request_message(rec, mav.MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 99)
verdicts.append(probe(rec, "pull INHIBIT undefined id 99 FAILED",
                      {"ack": FAILED, "report_kind": "PAYLOAD_INHIBIT",
                       "reports": lambda n: n == 0},
                      "undefined", *drain(rec, "undefined inhibit")))

with open(os.path.join(run_dir, "events.jsonl"), "w") as out:
    for row in rec.lines:
        out.write(json.dumps(row) + "\n")
print("records:", run_dir)
sys.exit(0 if all(v == "PASS" for v in verdicts) else 1)
