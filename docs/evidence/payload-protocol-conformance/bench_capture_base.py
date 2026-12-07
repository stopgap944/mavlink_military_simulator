#!/usr/bin/env python3
"""Bench-link capture harness for the payload protocol conformance pass.

Standard library only, and in the style of the prior art this imitates
(docs/evidence/generic-payload-manager/bench_capture.py): the CDC-ACM port is opened
with os.open, put into raw mode with termios, read with select, and MAVLink v2
frames are parsed and CRC-validated by hand. No pyserial, no pymavlink, no
generated Python dialect module.

Message ids and per-message crc_extra are scanned out of the generated headers
(deps/generated/include, regenerated from the two pinned dialect checkouts), so
this script cannot drift from the dialect the firmware was built against.

Added over the prior-art harness, because this pass is about answers rather than
about rates:

  * PAYLOAD_OPERATION_CANCEL outbound, the cancel exchange's own turn.
  * decoders for the fields the new answers ride on: change_source and its
    requester pair on PAYLOAD_STATE, cancel_time_usec and the preempting triple
    on PAYLOAD_OPERATION_STATUS, the target pair on TIMESYNC.
  * a Capture object that keeps every frame of the run, prints a labelled step
    per protocol exchange, measures intervals over counted windows, and checks
    each claim against the numbers on the payload table row itself
    (load_row() reads them out of lib/payload_manager/payload_manager.c).

Usage: import from a run script, see bench_capture_dropper_pc.py.
"""
import glob
import math
import os
import re
import select
import struct
import sys
import termios
import time

PORT = "/dev/cu.usbmodem21213101"
if not os.path.exists(PORT):
    # macOS renames the CDC-ACM node after a re-flash, so the recorded name is a
    # preference rather than a fact. Take whatever the board enumerated as.
    _found = sorted(glob.glob("/dev/cu.usbmodem*"))
    if _found:
        PORT = _found[0]
STX = 0xFD
CLIENT_SYS = 1
CLIENT_COMP = 0
# The requester component on operation frames. Processing Order step 3 gives a
# request whose requester key carries a 0 no status at all ("no status could
# be matched to it"), so an operation client must name itself: 0 asks
# inaudibly. Commands are exempt — COMMAND_LONG has no requester key — so
# their frames keep CLIENT_COMP.
OP_REQUESTER_COMP = 17
DEV_SYS = 2
DEV_COMP = 190

HERE = os.path.dirname(os.path.abspath(__file__))
# Three levels up: commit 81c744a moved this directory from
# .scratch/<slug>/ (two levels) to docs/evidence/<slug>/, and the firmware
# moved under payload_manager_firmware/. With the old two-level REPO every
# glob missed and the harness parsed with empty id/CRC tables.
REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
GEN_ROOT = os.path.join(REPO, "deps", "generated", "include")
TABLE_SRC = os.path.join(REPO, "payload_manager_firmware", "lib",
                         "payload_manager", "payload_manager.c")


# ---- message ids and crc_extra, resolved by scanning the generated headers ----
def load_msg_ids(root):
    names = {}
    ids = {}
    for path in glob.glob(root + "/**/*.h", recursive=True):
        with open(path, "r", errors="ignore") as fh:
            for line in fh:
                if not line.startswith("#define MAVLINK_MSG_ID_"):
                    continue
                toks = line.split()
                if len(toks) != 3:
                    continue
                token, val = toks[1], toks[2]
                if not val.isdigit():
                    continue
                bare = token[len("MAVLINK_MSG_ID_"):]
                for suf in ("_LEN", "_MIN_LEN", "_CRC"):
                    if bare.endswith(suf):
                        break
                else:
                    ids[int(val)] = bare
                    names[bare] = int(val)
    return names, ids


NAMES, IDS = load_msg_ids(GEN_ROOT)


def load_crc_extra(root):
    ex = {}
    for path in glob.glob(root + "/**/*.h", recursive=True):
        with open(path, "r", errors="ignore") as fh:
            for line in fh:
                if (line.startswith("#define MAVLINK_MSG_ID_")
                        and line.rstrip().split()[-1].isdigit()):
                    token = line.split()[1]
                    if token.endswith("_CRC"):
                        msg = token[len("MAVLINK_MSG_ID_"):-len("_CRC")]
                        if msg in NAMES:
                            ex[NAMES[msg]] = int(line.split()[2])
    return ex


CRC_EXTRA = load_crc_extra(GEN_ROOT)


def crc_acc(b, crc):
    t = b ^ (crc & 0xFF)
    t = (t ^ ((t << 4) & 0xFF)) & 0xFF
    return ((crc >> 8) ^ (t << 8) ^ (t << 3) ^ (t >> 4)) & 0xFFFF


_seq = [0]


def build(msgid, payload, sys_id=CLIENT_SYS, comp_id=CLIENT_COMP):
    s = _seq[0] & 0xFF
    _seq[0] += 1
    body = (bytes([len(payload), 0, 0, s, sys_id, comp_id,
                   msgid & 0xFF, (msgid >> 8) & 0xFF, (msgid >> 16) & 0xFF])
            + payload)
    crc = 0xFFFF
    for b in body:
        crc = crc_acc(b, crc)
    crc = crc_acc(CRC_EXTRA.get(msgid, 0), crc)
    return bytes([STX]) + body + bytes([crc & 0xFF, (crc >> 8) & 0xFF])


# ---- outbound frame payloads (struct-declaration order = wire order) ----
def cmd_long(command, p1=0, p2=0, p3=0, p4=0, p5=0, p6=0, p7=0):
    fl = struct.pack("<7f", float(p1), float(p2), float(p3), float(p4),
                     float(p5), float(p6), float(p7))
    return fl + struct.pack("<HBBB", command, DEV_SYS, DEV_COMP, 0)


def timesync(tc1=0, ts1=0):
    return struct.pack("<qq", tc1, ts1) + bytes([0, 0])


def op_request(operation, payload_id, function_id, session_id, request_id,
               instance_epoch=0, valid_for_msec=1000):
    b = bytearray(115)
    struct.pack_into("<Q", b, 0, int(time.monotonic() * 1e6) & 0xFFFFFFFFFFFFFFFF)
    struct.pack_into("<Q", b, 8, instance_epoch)
    struct.pack_into("<I", b, 16, request_id)
    struct.pack_into("<I", b, 20, session_id)
    struct.pack_into("<I", b, 24, valid_for_msec)
    struct.pack_into("<I", b, 28, 0)         # descriptor_revision
    struct.pack_into("<H", b, 32, payload_id)
    struct.pack_into("<H", b, 34, function_id)
    struct.pack_into("<4H", b, 36, 0, 0, 0, 0)  # profile/action/property/binding
    b[44] = 0                                # input_len
    b[45] = DEV_SYS
    b[46] = DEV_COMP
    b[47] = CLIENT_SYS                       # requester_system_id
    b[48] = OP_REQUESTER_COMP                # requester_component_id
    b[49] = 51                               # time_basis INSTANCE_MONOTONIC
    b[50] = operation
    return bytes(b)


def op_cancel(payload_id, function_id, session_id, request_id,
              valid_for_msec=1000):
    b = bytearray(29)
    struct.pack_into("<Q", b, 0, int(time.monotonic() * 1e6) & 0xFFFFFFFFFFFFFFFF)
    struct.pack_into("<I", b, 8, request_id)
    struct.pack_into("<I", b, 12, session_id)
    struct.pack_into("<I", b, 16, valid_for_msec)
    struct.pack_into("<H", b, 20, payload_id)
    struct.pack_into("<H", b, 22, function_id)
    b[24] = DEV_SYS
    b[25] = DEV_COMP
    b[26] = CLIENT_SYS
    b[27] = OP_REQUESTER_COMP
    b[28] = 51
    return bytes(b)


# ---- field decoders ----
def g8(p, o):
    return p[o] if o < len(p) else 0


def g16(p, o):
    return struct.unpack_from("<H", p, o)[0] if o + 2 <= len(p) else 0


def g32(p, o):
    return struct.unpack_from("<I", p, o)[0] if o + 4 <= len(p) else 0


def gu64(p, o):
    return struct.unpack_from("<Q", p, o)[0] if o + 8 <= len(p) else 0


def gi64(p, o):
    return struct.unpack_from("<q", p, o)[0] if o + 8 <= len(p) else 0


def gf(p, o):
    return struct.unpack_from("<f", p, o)[0] if o + 4 <= len(p) else 0.0


def gs(p, o, n):
    if o >= len(p):
        return ""
    return p[o:o + n].split(b"\x00")[0].decode("ascii", "replace")


ACT = {0: "UNKNOWN", 15: "DISARMED", 51: "ARMING", 60: "ARMED", 85: "ACTIVATING",
       90: "ACTIVE", 102: "INACTIVE", 105: "DEACTIVATING", 150: "COMPLETED"}
AVAIL = {0: "UNKNOWN", 15: "NOT_PRESENT", 51: "UNAVAILABLE", 60: "AVAILABLE"}
HEALTH = {0: "UNKNOWN", 15: "NOMINAL", 51: "DEGRADED", 60: "FAULT"}
DQUAL = {0: "UNKNOWN", 15: "NOT_APPLICABLE", 51: "UNUSABLE", 60: "DEGRADED",
         85: "NOMINAL"}
INH_STATE = {0: "UNKNOWN", 15: "CLEAR", 51: "ACTIVE", 60: "FAULT"}
INH_REASON = {0: "UNKNOWN", 1: "DEV_INTERLOCK", 2: "HEALTH", 3: "RESOURCE",
              4: "ENVIRONMENT", 5: "COMMUNICATION", 6: "EXT_PERMISSION",
              7: "LOCKOUT"}
ROLE = {0: "NONE", 15: "EVIDENCE", 51: "REMAINING_UNTIL_CLEAR"}
RES_STATE = {0: "UNKNOWN", 15: "AVAILABLE", 51: "EXHAUSTED"}
OP = {0: "NONE", 15: "ARM", 51: "DISARM", 60: "ACTIVATE", 85: "DEACTIVATE",
      90: "RESET", 102: "RUN_SELF_TEST", 105: "PROFILE"}
STAGE = {0: "UNKNOWN", 15: "RECEIVED", 51: "ACCEPTED", 60: "EXECUTING",
         85: "COMPLETED", 90: "REJECTED", 102: "FAILED", 105: "CANCELLING",
         150: "CANCELLED"}
RESULT = {0: "UNKNOWN", 15: "SUCCESS", 51: "UNSUPPORTED", 60: "INVALID_TARGET",
          85: "STALE_INSTANCE", 90: "EXPIRED", 102: "INHIBITED", 105: "UNAVAILABLE",
          150: "FAULT", 153: "DENIED", 165: "DUPLICATE", 170: "FAILED",
          195: "CANCELLED", 204: "INVALID_INPUT", 240: "UNKNOWN_ACTION",
          255: "PROFILE_MISMATCH", 771: "OUTPUT_TOO_LARGE", 780: "CANCEL_REFUSED",
          816: "WRONG_STATE", 831: "PREEMPTED", 854: "NOT_IN_CONTROL",
          857: "TEMPORARILY_REJECTED"}
CHG = {0: "UNKNOWN", 15: "REQUEST", 51: "BOUND_SERVICE", 60: "FUNCTION",
       85: "EXTERNAL_INPUT", 90: "POLICY"}
SELF_ACT = {0: "UNKNOWN", 15: "DISABLED", 51: "ENABLED"}
CAT_STATE = {0: "UNKNOWN", 15: "AVAILABLE", 51: "GENERATING", 60: "UNAVAILABLE"}
MEAS_KIND = {12: "DURATION_REMAINING_S"}
PATTERN = {15: "SINGLE", 51: "MULTIPLE", 60: "CONTINUOUS", 85: "INDEFINITE",
           102: "REPLENISHED"}
ACK = {0: "ACCEPTED", 1: "TEMPORARILY_REJECTED", 2: "DENIED", 3: "UNSUPPORTED",
       4: "FAILED", 5: "IN_PROGRESS", 6: "CANCELLED", 7: "COMMAND_LONG_ONLY",
       8: "COMMAND_INT_ONLY"}


def decode(msgid, p):
    """Return (kind, text, fields) for one received frame payload."""
    kind = IDS.get(msgid, str(msgid))
    if len(p) < 136:
        p = p + b"\x00" * (136 - len(p))   # v2 trims trailing zeros; pad like the receiver
    f = {"kind": kind}
    if kind == "HEARTBEAT":
        f.update(custom=ACT.get(g32(p, 0), g32(p, 0)), status=g8(p, 7))
        text = "custom=%s status=%d" % (f["custom"], f["status"])
    elif kind == "COMMAND_ACK":
        f.update(command=g16(p, 0), result=g8(p, 2),
                 target=(g8(p, 8), g8(p, 9)))
        text = "cmd=%d result=%d(%s) tgt=(%d,%d)" % (
            f["command"], f["result"], ACK.get(f["result"], "?"),
            f["target"][0], f["target"][1])
    elif kind == "TIMESYNC":
        f.update(tc1=gi64(p, 0), ts1=gi64(p, 8),
                 target=(g8(p, 16), g8(p, 17)))
        text = "tc1=%d ts1=%d tgt=(%d,%d)" % (f["tc1"], f["ts1"],
                                              f["target"][0], f["target"][1])
    elif kind == "STATUSTEXT":
        f.update(severity=g8(p, 0), text=gs(p, 1, 50))
        text = "sev=%d %r" % (f["severity"], f["text"])
    elif kind == "PAYLOAD_INFO":
        f.update(payload_id=g16(p, 28), function_id=g16(p, 30),
                 pattern=g8(p, 38), instance_epoch=gu64(p, 8),
                 descriptor_revision=g32(p, 20), caps=g32(p, 24),
                 labels=(gs(p, 39, 32), gs(p, 71, 32)))
        text = ("pl=%d fn=%d caps=%d pat=%d(%s) drev=%d ep=%d plabel=%r "
                "flabel=%r") % (
            f["payload_id"], f["function_id"], f["caps"], f["pattern"],
            PATTERN.get(f["pattern"], "?"), f["descriptor_revision"],
            f["instance_epoch"], f["labels"][0], f["labels"][1])
    elif kind == "PAYLOAD_STATE":
        f.update(function_id=g16(p, 30), instance_epoch=gu64(p, 8),
                 observation_time_usec=gu64(p, 0), report_sequence=g32(p, 16),
                 act=ACT.get(g8(p, 36), g8(p, 36)),
                 avail=AVAIL.get(g8(p, 35), g8(p, 35)),
                 health=HEALTH.get(g8(p, 37), g8(p, 37)),
                 dq=DQUAL.get(g8(p, 38), g8(p, 38)),
                 change_source=CHG.get(g8(p, 39), g8(p, 39)),
                 change_requester=(g8(p, 40), g8(p, 41)),
                 self_activation=SELF_ACT.get(g8(p, 42), g8(p, 42)))
        text = ("fn=%d ep=%d seq=%d act=%s avail=%s health=%s dq=%s "
                "chg=%s chg_req=(%d,%d) self=%s") % (
            f["function_id"], f["instance_epoch"], f["report_sequence"],
            f["act"], f["avail"], f["health"], f["dq"], f["change_source"],
            f["change_requester"][0], f["change_requester"][1],
            f["self_activation"])
    elif kind == "PAYLOAD_RESOURCE":
        f.update(function_id=g16(p, 42), resource_id=g16(p, 44),
                 report_sequence=g32(p, 16), remaining=g32(p, 32),
                 capacity=g32(p, 36), observation_time_usec=gu64(p, 0),
                 state=RES_STATE.get(g8(p, 49)))
        text = "fn=%d res=%d seq=%d rem=%d cap=%d state=%s" % (
            f["function_id"], f["resource_id"], f["report_sequence"],
            f["remaining"], f["capacity"], f["state"])
    elif kind == "PAYLOAD_INHIBIT":
        f.update(function_id=g16(p, 30), inhibit_id=g16(p, 32),
                 report_sequence=g32(p, 16), measurement_id=g16(p, 34),
                 role=ROLE.get(g8(p, 42)),
                 state=INH_STATE.get(g8(p, 40)),
                 reason=INH_REASON.get(g8(p, 41)))
        text = "fn=%d iid=%d seq=%d mid=%d role=%s state=%s reason=%s" % (
            f["function_id"], f["inhibit_id"], f["report_sequence"],
            f["measurement_id"], f["role"], f["state"], f["reason"])
    elif kind == "PAYLOAD_MEASUREMENT":
        f.update(function_id=g16(p, 50), measurement_id=g16(p, 52),
                 report_sequence=g32(p, 20), value=gf(p, 16),
                 kind=MEAS_KIND.get(g16(p, 54), g16(p, 54)))
        text = "fn=%d mid=%d seq=%d kind=%s val=%.3f" % (
            f["function_id"], f["measurement_id"], f["report_sequence"],
            f["kind"], f["value"])
    elif kind == "PAYLOAD_CATALOGUE_STATUS":
        dig = p[46:78] if len(p) >= 78 else b""
        f.update(manager_epoch=gu64(p, 0), payloads=g16(p, 36),
                 functions=g16(p, 38), report_sequence=g32(p, 24),
                 catalogue_revision=g32(p, 16), catalogue_file_crc=g32(p, 20),
                 state=CAT_STATE.get(g8(p, 44)),
                 requester=(g8(p, 42), g8(p, 43)),
                 digest_zero=dig == b"\x00" * 32)
        text = ("mepoch=%d rev=%d fcrc=%08x pc=%d fc=%d seq=%d state=%s "
                "req=(%d,%d) digest0=%s") % (
            f["manager_epoch"], f["catalogue_revision"],
            f["catalogue_file_crc"], f["payloads"], f["functions"],
            f["report_sequence"], f["state"], f["requester"][0],
            f["requester"][1], "allzero" if f["digest_zero"] else dig[:4].hex())
    elif kind == "COMPONENT_METADATA":
        f.update(file_crc=g32(p, 4), uri=gs(p, 8, 100))
        text = "fcrc=%08x uri=%r" % (f["file_crc"], f["uri"])
    elif kind == "FILE_TRANSFER_PROTOCOL":
        # 110: 3 target bytes then the 251-byte FTP payload (12-byte header +
        # data). Decode the header and carry the data bytes; the run script
        # reassembles bursts.
        seq = g16(p, 3)
        session = g8(p, 5)
        opcode = g8(p, 6)
        size = g8(p, 7)
        req_op = g8(p, 8)
        burst_complete = g8(p, 9)
        offset = g32(p, 11)
        f.update(target=(g8(p, 0), g8(p, 1)), ftp_seq=seq, session=session,
                 opcode=opcode, size=size, req_opcode=req_op,
                 burst_complete=burst_complete, offset=offset,
                 data=p[15:15 + size])
        text = ("tgt=(%d,%d) seq=%d sess=%d op=%d sz=%d req_op=%d burst=%d "
                "off=%d") % (g8(p, 0), g8(p, 1), seq, session, opcode, size,
                             req_op, burst_complete, offset)
    elif kind == "EVENT":
        f.update(wire_id=g32(p, 0), event_time_boot_ms=g32(p, 4),
                 sequence=g16(p, 8),
                 dest=(g8(p, 11), g8(p, 10)),  # system, component
                 log_levels=g8(p, 12), args=bytes(p[13:53]))
        text = ("id=%d seq=%d dest=(%d,%d) logs=%d args=%s") % (
            f["wire_id"], f["sequence"], f["dest"][0], f["dest"][1],
            f["log_levels"], f["args"][:12].hex())
    elif kind == "CURRENT_EVENT_SEQUENCE":
        f.update(sequence=g16(p, 0), flags=g8(p, 2))
        text = "seq=%d flags=%d%s" % (
            f["sequence"], f["flags"],
            " RESET" if f["flags"] & 1 else "")
    elif kind == "RESPONSE_EVENT_ERROR":
        f.update(requested_sequence=g16(p, 0), oldest_available=g16(p, 2),
                 target=(g8(p, 4), g8(p, 5)), reason=g8(p, 6))
        text = "req_seq=%d oldest=%d tgt=(%d,%d) reason=%d" % (
            f["requested_sequence"], f["oldest_available"], f["target"][0],
            f["target"][1], f["reason"])
    elif kind == "PAYLOAD_OPERATION_STATUS":
        f.update(operation=OP.get(g8(p, 61), g8(p, 61)),
                 stage=STAGE.get(g8(p, 62), g8(p, 62)),
                 result=RESULT.get(g16(p, 56), g16(p, 56)),
                 result_raw=g16(p, 56), function_id=g16(p, 46),
                 request_id=g32(p, 32), session_id=g32(p, 36),
                 requested_epoch=gu64(p, 8), current_epoch=gu64(p, 16),
                 result_time_usec=gu64(p, 0), cancel_time_usec=gu64(p, 24),
                 target=(g8(p, 65), g8(p, 66)),
                 requester=(g8(p, 67), g8(p, 68)),
                 preempting=(g8(p, 69), g8(p, 70), g8(p, 135)))
        text = ("op=%s stage=%s result=%s fn=%d req=%d sess=%d redep=%d "
                "curep=%d tgt=(%d,%d) reqp=(%d,%d) cancel_t=%d "
                "preempt=(%d,%d,%s)") % (
            f["operation"], f["stage"], f["result"], f["function_id"],
            f["request_id"], f["session_id"], f["requested_epoch"],
            f["current_epoch"], f["target"][0], f["target"][1],
            f["requester"][0], f["requester"][1], f["cancel_time_usec"],
            f["preempting"][0], f["preempting"][1], f["preempting"][2])
    else:
        text = ""
    return kind, text, f


class Reader(object):
    def __init__(self, fd):
        self.fd = fd
        self.buf = b""
        self.bad = 0

    def _crc_ok(self, frame):
        ln = frame[1]
        msgid = frame[7] | (frame[8] << 8) | (frame[9] << 16)
        crc = 0xFFFF
        for b in frame[1:10 + ln]:
            crc = crc_acc(b, crc)
        crc = crc_acc(CRC_EXTRA.get(msgid, 0), crc)
        got = frame[10 + ln] | (frame[11 + ln] << 8)
        return crc == got

    def _take_complete(self):
        out = []
        while True:
            i = self.buf.find(bytes([STX]))
            if i < 0:
                self.buf = b""
                return out
            if i > 0:
                self.bad += i
                self.buf = self.buf[i:]
            if len(self.buf) < 2:
                return out
            ln = self.buf[1]
            if len(self.buf) < 12 + ln:
                return out
            frame = self.buf[:12 + ln]
            if self._crc_ok(frame):
                self.buf = self.buf[12 + ln:]
                out.append((frame, time.monotonic()))
            else:
                self.bad += 1
                self.buf = frame[1:] + self.buf[12 + ln:]

    def frames(self, deadline):
        out = []
        out.extend(self._take_complete())
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return out
            r, _, _ = select.select([self.fd], [], [], min(remaining, 0.2))
            if not r:
                continue
            self.buf += os.read(self.fd, 4096)
            out.extend(self._take_complete())

    def send(self, frame):
        os.write(self.fd, frame)

    def send_burst(self, frames):
        """One os.write of every frame: one host write, one CDC OUT transfer."""
        os.write(self.fd, b"".join(frames))


def open_port():
    fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY)
    a = termios.tcgetattr(fd)
    _iflag, _oflag, cflag, _lflag, _ispeed, _ospeed, cc = a
    iflag = 0
    oflag = 0
    lflag = 0
    cflag = (cflag | termios.CREAD | termios.CLOCAL | termios.CS8) & ~termios.PARENB
    termios.tcsetattr(fd, termios.TCSANOW, [iflag, oflag, cflag, lflag,
                                            termios.B9600, termios.B9600, cc])
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


# ---- the payload table row, read out of the firmware source ----
FIELD_DEFAULTS = {"activation_duration_usec": 0, "stop_duration_usec": 0,
                  "self_activation_delay_usec": 0, "cancel_response_usec": 0,
                  "cancel_decision_usec": 0, "valid_for_msec": 0,
                  "burst_size": 0, "activation_pattern": 0}

ENUM_VALUE = {}


def enum_value(enum_name, value_name):
    """Resolve an enumerator (activation_pattern, activation_state) from the
    generated headers, so the row can be read without hard-coding numbers."""
    if not ENUM_VALUE:
        for path in glob.glob(GEN_ROOT + "/**/*.h", recursive=True):
            with open(path, "r", errors="ignore") as fh:
                for line in fh:
                    m = re.match(r"\s*([A-Z0-9_]+)=(\d+)\s*,", line)
                    if m:
                        ENUM_VALUE[m.group(1)] = int(m.group(2))
    return ENUM_VALUE.get(value_name, 0)


def _balanced_blocks(text):
    """The brace-balanced entries of a C initialiser list, in order."""
    out = []
    depth = 0
    cur = []
    for ch in text:
        if ch == "{":
            depth += 1
            if depth == 2:
                cur = []
                continue
        elif ch == "}":
            if depth == 2:
                out.append("".join(cur))
                depth -= 1
                continue
        if depth >= 2:
            cur.append(ch)
    return out


def _fields_of(text):
    d = {}
    for m in re.finditer(r"\.(\w+)\s*=\s*([^{};]+?),\s*\n", text + "\n"):
        name, raw = m.group(1), " ".join(m.group(2).split())
        if name == "function_label" or name == "payload_label":
            d[name] = raw.strip('"')
        elif re.match(r"^-?[0-9]+(\.[0-9]+)?f?$", raw):
            d[name] = int(float(raw.rstrip("f")))
        elif raw.startswith("PAYLOAD_") or raw.startswith("PM_"):
            d[name] = enum_value(raw, raw)
        else:
            d[name] = raw
    return d


def load_row(row="dropper"):
    """The row's own numbers, so a capture asserts against the configured data.

    Reads pm_config_<row> in lib/payload_manager/payload_manager.c: the
    payload-level fields and one dict per Function entry. Nothing here changes
    the firmware; when the row moves, the expectation in the run script moves.
    """
    src = open(TABLE_SRC, "r").read()
    m = re.search(r"const struct pm_config pm_config_%s = \{(.*?)\n\};" % row,
                  src, re.S)
    if not m:
        raise SystemExit("no pm_config_%s in %s" % (row, TABLE_SRC))
    block = m.group(0)
    row_fields = {}
    head, _, tail = block.partition(".functions = {")
    row_fields.update(_fields_of(head))
    fn_blocks = _balanced_blocks("{" + tail)
    functions = []
    for fb in fn_blocks:
        d = dict(FIELD_DEFAULTS)
        d.update(_fields_of(fb))
        functions.append(d)
    return row_fields, functions


# ---- the capture ----
class Capture(object):
    """Keeps every frame of the run and prints the evidence, step by step."""

    def __init__(self, fd, quiet_below=None):
        self.rd = Reader(fd)
        self.t0 = time.monotonic()
        self.master = []          # (t_host, kind, text, fields, wire_len)
        self.failures = []
        self.checks = 0
        self.bad_at_drain = 0
        self.quiet_below = quiet_below
        self.hb = []

    # -- raw collection --
    def _collect(self, deadline):
        got = []
        for fr, at in self.rd.frames(deadline):
            msgid = fr[7] | (fr[8] << 8) | (fr[9] << 16)
            ln = fr[1]
            kind, text, fields = decode(msgid, fr[10:10 + ln])
            t = at - self.t0
            rec = (t, kind, text, fields, ln)
            self.master.append(rec)
            got.append(rec)
            if kind == "HEARTBEAT":
                self.hb.append(t)
        return got

    def drain(self, seconds=1.0):
        """Discard the CDC backlog burst the port open pushes at us."""
        time.sleep(0.15)
        frames = self.rd.frames(time.monotonic() + seconds)
        kinds = {}
        for fr, _at in frames:
            msgid = fr[7] | (fr[8] << 8) | (fr[9] << 16)
            k = IDS.get(msgid, str(msgid))
            kinds[k] = kinds.get(k, 0) + 1
        print("== drained %d backlog frame(s) in the first %.1f s: %s"
              % (len(frames), seconds, dict(sorted(kinds.items()))))
        print("   bad/resync bytes: %d" % self.rd.bad)
        self.bad_at_drain = self.rd.bad
        return kinds

    # -- labelled steps --
    def step(self, label, frames=(), window=1.5, burst=False, show=True):
        print("\n=== %s ===" % label)
        mark = len(self.master)
        if burst and frames:
            self.rd.send_burst(frames)
        else:
            for f in frames:
                self.rd.send(f)
        bad_before = self.rd.bad
        got = self._collect(time.monotonic() + window)
        if show:
            for t, kind, text, _fields, _ln in got:
                print("  [%7.3f] %-26s %s" % (t, kind, text))
            if self.rd.bad != bad_before:
                print("   (+%d bad/resync byte(s) during this step)"
                      % (self.rd.bad - bad_before))
        assert mark + len(got) == len(self.master)
        return got

    def watch(self, label, seconds, show=True):
        return self.step(label, (), seconds, show=show)

    # -- claims --
    def check(self, claim, ok, detail=""):
        self.checks += 1
        print("  %s %s%s" % ("PASS" if ok else "FAIL", claim,
                             ("  -> " + str(detail)) if detail else ""))
        if not ok:
            self.failures.append(claim)
        return ok


# -- helpers over a collected window --
def only(got, kind):
    return [r for r in got if r[1] == kind]


def statuses(got, kind="PAYLOAD_OPERATION_STATUS", **match):
    out = []
    for r in only(got, kind):
        f = r[3]
        if all(f.get(k) == v for k, v in match.items()):
            out.append(r)
    return out


def states(got, fn=None, act=None):
    out = []
    for r in only(got, "PAYLOAD_STATE"):
        f = r[3]
        if fn is not None and f["function_id"] != fn:
            continue
        if act is not None and f["act"] != act:
            continue
        out.append(r)
    return out


def census(records):
    counts = {}
    for r in records:
        counts[r[1]] = counts.get(r[1], 0) + 1
    return counts


def gaps(times):
    return [round(times[i + 1] - times[i], 3) for i in range(len(times) - 1)]


def median(xs):
    if not xs:
        return 0.0
    s = sorted(xs)
    n = len(s)
    return s[n // 2] if n % 2 else 0.5 * (s[n // 2 - 1] + s[n // 2])


def header(title, image, build_cmd, row_fields, functions, row="dropper"):
    _row_label.current = row
    print("# %s" % title)
    print("# device: Teensy 4.0 sys %d comp %d at %s" % (DEV_SYS, DEV_COMP, PORT))
    print("# image: %s" % image)
    print("# build: %s" % build_cmd)
    print("# branch tip: %s" % git_tip())
    print("# row: payload %d '%s', bench_time_scale %.2f, budget %d fps, "
          "reserve %d fps, wildcard inventory %d, safe separation %.1f s" % (
              row_fields.get("payload_id", 0),
              row_label(row_fields),
              row_fields.get("bench_time_scale", 1.0),
              row_fields.get("bench_link_periodic_budget_fps", 0),
              row_fields.get("bench_link_reserve_fps", 0),
              row_fields.get("bench_link_max_wildcard_inventory", 0),
              row_fields.get("safe_separation_duration_usec", 0) / 1e6))
    for fn in functions:
        print("#   fn %d %s: pattern %d, activation %d us, stop %d us, "
              "self_activation_delay %d us, cancel_response %d us, "
              "cancel_decision %d us" % (
                  fn["function_id"], fn.get("function_label", "?"),
                  fn.get("activation_pattern", 0),
                  fn.get("activation_duration_usec", 0),
                  fn.get("stop_duration_usec", 0),
                  fn.get("self_activation_delay_usec", 0),
                  fn.get("cancel_response_usec", 0),
                  fn.get("cancel_decision_usec", 0)))
    print("# started %s" % time.strftime("%Y-%m-%d %H:%M:%S %Z"))


def row_label(row_fields):
    """The row's payload_label is a string literal the number scanner skips."""
    return load_row_labels().get(_row_label.current, "?")


_row_label = type("L", (), {"current": "dropper"})


def load_row_labels():
    src = open(TABLE_SRC, "r").read()
    out = {}
    for m in re.finditer(r"const struct pm_config pm_config_(\w+) = \{(.*?)\n\};",
                         src, re.S):
        lab = re.search(r'\.payload_label = "([^"]+)"', m.group(2))
        out[m.group(1)] = lab.group(1) if lab else "?"
    return out


def git_tip():
    try:
        h = os.popen("git -C %s rev-parse --short HEAD" % REPO).read().strip()
        b = os.popen("git -C %s branch --show-current" % REPO).read().strip()
        dirty = os.popen("git -C %s status --porcelain -- src lib deps "
                         "boards prj.conf Kconfig CMakeLists.txt" % REPO
                         ).read().strip()
        return "%s on %s%s" % (h, b, " (dirty)" if dirty else "")
    except Exception as e:                                  # noqa: BLE001
        return "unknown (%s)" % e


def finish(cap):
    print("\n################ SUMMARY ################")
    counts = census(cap.master)
    print("capture span: %.2f s, %d frames total, %d bad/resync byte(s) "
          "(%d of them in the backlog burst, %d after it)" % (
              time.monotonic() - cap.t0, len(cap.master), cap.rd.bad,
              cap.bad_at_drain, cap.rd.bad - cap.bad_at_drain))
    print("message kinds seen (count):")
    for k in sorted(counts):
        print("  %-30s %d" % (k, counts[k]))
    if "STATUSTEXT" not in counts:
        print("  STATUSTEXT: never seen in this capture")
    if len(cap.hb) >= 3:
        print("heartbeat count: %d, intervals: %s" % (len(cap.hb), gaps([h for h in cap.hb])))
    print("claims checked: %d, failures: %d %s" % (
        cap.checks, len(cap.failures), cap.failures))
    if cap.failures:
        sys.exit(1)
