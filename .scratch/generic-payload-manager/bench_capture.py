#!/usr/bin/env python3
"""Bench-link capture for the Teensy 4.0 simulated Payload (ticket 13).

Standard library only: open the CDC-ACM port with os.open, set raw mode with
termios, read with select, and parse MAVLink v2 frames by hand. No pyserial, no
pymavlink, no dialect python module.

Run a scripted bomb run and record the exact message set seen over the whole
capture. See bench-capture-bomb.md for the evidence this produced.
"""
import os
import sys
import time
import glob
import select
import struct
import termios

PORT = "/dev/cu.usbmodem21213101"
STX = 0xFD
CLIENT_SYS = 1
CLIENT_COMP = 0
DEV_SYS = 2
DEV_COMP = 190

# ---- message ids, resolved by scanning the generated headers ----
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

GEN_ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "..", "..", "lib", "generated", "include")
NAMES, IDS = load_msg_ids(os.path.normpath(GEN_ROOT))

def crc_acc(b, crc):
    t = b ^ (crc & 0xFF)
    t = (t ^ ((t << 4) & 0xFF)) & 0xFF
    return ((crc >> 8) ^ (t << 8) ^ (t << 3) ^ (t >> 4)) & 0xFFFF

def load_crc_extra(root):
    ex = {}
    for path in glob.glob(root + "/**/*.h", recursive=True):
        with open(path, "r", errors="ignore") as fh:
            for line in fh:
                if line.startswith("#define MAVLINK_MSG_ID_") and line.rstrip().split()[-1].isdigit():
                    token = line.split()[1]
                    if token.endswith("_CRC"):
                        msg = token[len("MAVLINK_MSG_ID_"):-len("_CRC")]
                        if msg in NAMES:
                            ex[NAMES[msg]] = int(line.split()[2])
    return ex
CRC_EXTRA = load_crc_extra(os.path.normpath(GEN_ROOT))

_seq = [0]
def build(msgid, payload):
    s = _seq[0] & 0xFF
    _seq[0] += 1
    body = bytes([len(payload), 0, 0, s, CLIENT_SYS, CLIENT_COMP,
                  msgid & 0xFF, (msgid >> 8) & 0xFF, (msgid >> 16) & 0xFF]) + payload
    crc = 0xFFFF
    for b in body:
        crc = crc_acc(b, crc)
    crc = crc_acc(CRC_EXTRA.get(msgid, 0), crc)
    return bytes([STX]) + body + bytes([crc & 0xFF, (crc >> 8) & 0xFF])

# ---- outbound frame payloads (struct-declaration order = wire order) ----
def cmd_long(command, p1=0, p2=0, p3=0, p4=0, p5=0, p6=0, p7=0):
    fl = struct.pack("<7f", p1, p2, p3, p4, p5, p6, p7)
    return fl + struct.pack("<HBBB", command, DEV_SYS, DEV_COMP, 0)

def timesync(tc1=0, ts1=0):
    return struct.pack("<qq", tc1, ts1) + bytes([0, 0])

def op_request(operation, payload_id, function_id, session_id, request_id,
               instance_epoch=0):
    b = bytearray(115)
    struct.pack_into("<Q", b, 0, int(time.monotonic() * 1e6) & 0xFFFFFFFFFFFFFFFF)  # request_time
    struct.pack_into("<Q", b, 8, instance_epoch)
    struct.pack_into("<I", b, 16, request_id)
    struct.pack_into("<I", b, 20, session_id)
    struct.pack_into("<I", b, 24, 1000)      # valid_for_msec
    struct.pack_into("<I", b, 28, 0)         # descriptor_revision
    struct.pack_into("<H", b, 32, payload_id)
    struct.pack_into("<H", b, 34, function_id)
    struct.pack_into("<4H", b, 36, 0, 0, 0, 0)  # profile/action/property/binding
    b[44] = 0                                # input_len
    b[45] = DEV_SYS
    b[46] = DEV_COMP
    b[47] = CLIENT_SYS                       # requester_system_id
    b[48] = CLIENT_COMP                      # requester_component_id
    b[49] = 51                               # time_basis INSTANCE_MONOTONIC
    b[50] = operation
    return bytes(b)

# ---- field decoders ----
def g8(p, o):  return p[o] if o < len(p) else 0
def g16(p, o): return struct.unpack_from("<H", p, o)[0] if o + 2 <= len(p) else 0
def g32(p, o): return struct.unpack_from("<I", p, o)[0] if o + 4 <= len(p) else 0
def gu64(p, o):return struct.unpack_from("<Q", p, o)[0] if o + 8 <= len(p) else 0
def gf(p, o):  return struct.unpack_from("<f", p, o)[0] if o + 4 <= len(p) else 0.0
def gs(p, o, n): return p[o:o+n].split(b"\x00")[0].decode("ascii", "replace") if o < len(p) else ""

ACT = {0:"UNKNOWN",15:"DISARMED",51:"ARMING",60:"ARMED",85:"ACTIVATING",
       90:"ACTIVE",102:"INACTIVE",105:"DEACTIVATING",150:"COMPLETED"}
AVAIL = {0:"UNKNOWN",15:"NOT_PRESENT",51:"UNAVAILABLE",60:"AVAILABLE"}
HEALTH = {0:"UNKNOWN",15:"NOMINAL",51:"DEGRADED",60:"FAULT"}
DQUAL = {0:"UNKNOWN",15:"NOT_APPLICABLE",51:"UNUSABLE",60:"DEGRADED",85:"NOMINAL"}
INH_STATE = {0:"UNKNOWN",15:"CLEAR",51:"ACTIVE",60:"FAULT"}
INH_REASON = {0:"UNKNOWN",1:"DEV_INTERLOCK",2:"HEALTH",3:"RESOURCE",4:"ENVIRONMENT",
              5:"COMMUNICATION",6:"EXT_PERMISSION",7:"LOCKOUT"}
ROLE = {0:"NONE",15:"EVIDENCE",51:"REMAINING_UNTIL_CLEAR"}
RES_STATE = {0:"UNKNOWN",15:"AVAILABLE",51:"EXHAUSTED"}
OP = {0:"NONE",15:"ARM",51:"DISARM",60:"ACTIVATE",85:"DEACTIVATE",90:"RESET",
      102:"RUN_SELF_TEST",105:"PROFILE"}
STAGE = {0:"UNKNOWN",15:"RECEIVED",51:"ACCEPTED",60:"EXECUTING",85:"COMPLETED",
         90:"REJECTED",102:"FAILED",105:"CANCELLING",150:"CANCELLED"}
RESULT = {0:"UNKNOWN",15:"SUCCESS",51:"UNSUPPORTED",60:"INVALID_TARGET",85:"STALE_INSTANCE",
          90:"EXPIRED",102:"INHIBITED",105:"UNAVAILABLE",150:"FAULT",153:"DENIED",
          165:"DUPLICATE",170:"FAILED",195:"CANCELLED",204:"INVALID_INPUT",
          816:"WRONG_STATE",831:"PREEMPTED",857:"TEMPORARILY_REJECTED"}
CAT_STATE = {0:"UNKNOWN",15:"AVAILABLE",51:"GENERATING",60:"UNAVAILABLE"}
MEAS_KIND = {12:"DURATION_REMAINING_S"}

def decode(msgid, p):
    n = IDS.get(msgid, str(msgid))
    if len(p) < 136:
        p = p + b"\x00" * (136 - len(p))   # MAVLink v2 trims trailing zeros; pad like the receiver
    if n == "HEARTBEAT":
        return "type=%d ap=%d base=%d custom=%s status=%d" % (
            g8(p,4), g8(p,5), g8(p,6), ACT.get(g32(p,0),g32(p,0)), g8(p,7))
    if n == "COMMAND_ACK":
        return "cmd=%d result=%d" % (g16(p,0), g8(p,2))
    if n == "TIMESYNC":
        return "tc1=%d ts1=%d" % (struct.unpack_from("<q", p, 0)[0],
                                  struct.unpack_from("<q", p, 8)[0])
    if n == "PAYLOAD_INFO":
        return "pl=%d fn=%d type=%d caps=%d pat=%d ep=%d plabel=%r flabel=%r" % (
            g16(p,28), g16(p,30), g16(p,32), g32(p,24), g8(p,38), gu64(p,8),
            gs(p,39,32), gs(p,71,32))
    if n == "PAYLOAD_STATE":
        return "fn=%d ep=%d seq=%d act=%s avail=%s health=%s dq=%s self=%d" % (
            g16(p,30), gu64(p,8), g32(p,16), ACT.get(g8(p,36)), AVAIL.get(g8(p,35)),
            HEALTH.get(g8(p,37)), DQUAL.get(g8(p,38)), g8(p,42))
    if n == "PAYLOAD_RESOURCE":
        return "fn=%d res=%d seq=%d rem=%d cap=%d rep=%d state=%s" % (
            g16(p,42), g16(p,44), g32(p,16), g32(p,32), g32(p,36), g32(p,28),
            RES_STATE.get(g8(p,49)))
    if n == "PAYLOAD_INHIBIT":
        return "fn=%d iid=%d seq=%d mid=%d role=%s state=%s reason=%s" % (
            g16(p,30), g16(p,32), g32(p,16), g16(p,34), ROLE.get(g8(p,42)),
            INH_STATE.get(g8(p,40)), INH_REASON.get(g8(p,41)))
    if n == "PAYLOAD_MEASUREMENT":
        return "fn=%d mid=%d seq=%d kind=%s val=%.3f" % (
            g16(p,50), g16(p,52), g32(p,20), MEAS_KIND.get(g16(p,54),g16(p,54)),
            gf(p,16))
    if n == "PAYLOAD_CATALOGUE_STATUS":
        dig = p[46:78] if len(p) >= 78 else b""
        return "mepoch=%d pc=%d fc=%d seq=%d state=%s digest0=%s" % (
            gu64(p,0), g16(p,36), g16(p,38), g32(p,24), CAT_STATE.get(g8(p,44)),
            "allzero" if dig == b"\x00"*32 else dig[:4].hex())
    if n == "PAYLOAD_OPERATION_STATUS":
        return "op=%s stage=%s result=%s fn=%d req=%d sess=%d redep=%d curep=%d tgt=(%d,%d)" % (
            OP.get(g8(p,61)), STAGE.get(g8(p,62)), RESULT.get(g16(p,56),g16(p,56)),
            g16(p,46), g32(p,32), g32(p,36), gu64(p,8), gu64(p,16), g8(p,65), g8(p,66))
    return ""

class Reader:
    def __init__(self, fd):
        self.fd = fd
        self.buf = b""
        self.bad = 0
    def _take_complete(self):
        # Parse complete frames already in the buffer; return [(frame, t)].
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
    def _crc_ok(self, frame):
        ln = frame[1]
        msgid = frame[7] | (frame[8] << 8) | (frame[9] << 16)
        crc = 0xFFFF
        for b in frame[1:10 + ln]:
            crc = crc_acc(b, crc)
        crc = crc_acc(CRC_EXTRA.get(msgid, 0), crc)
        got = frame[10 + ln] | (frame[11 + ln] << 8)
        return crc == got
    def send(self, frame):
        os.write(self.fd, frame)

def open_port():
    fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY)
    a = termios.tcgetattr(fd)
    iflag, oflag, cflag, lflag, ispeed, ospeed, cc = a
    iflag = 0
    oflag = 0
    lflag = 0
    cflag = (cflag | termios.CREAD | termios.CLOCAL | termios.CS8) & ~termios.PARENB
    termios.tcsetattr(fd, termios.TCSANOW, [iflag, oflag, cflag, lflag,
                                             termios.B9600, termios.B9600, cc])
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd

def main():
    fd = open_port()
    rd = Reader(fd)
    t0 = time.monotonic()
    master = []   # (t, msgid, decoded)
    hb_times = []

    def step(label, frames_to_send=None, window=1.5):
        for f in (frames_to_send or []):
            rd.send(f)
        deadline = time.monotonic() + window
        got = []
        for fr, at in rd.frames(deadline):
            msgid = fr[7] | (fr[8] << 8) | (fr[9] << 16)
            ln = fr[1]
            payload = fr[10:10 + ln]
            dec = decode(msgid, payload)
            t = at - t0
            master.append((t, msgid, dec))
            got.append((t, msgid, dec))
            if IDS.get(msgid) == "HEARTBEAT":
                hb_times.append(t)
        print("\n=== %s ===" % label)
        for t, msgid, dec in got:
            print("  [%7.3f] %-28s %s" % (t, IDS.get(msgid, msgid), dec))
        if not got:
            print("  (no reply in window)")

    # ---- initial drain: the CDC ring backlog arrives as one burst ----
    # The backlog is pushed over USB the instant the host opens the port, so it
    # lands in a short burst well before the next 1 Hz heartbeat. Read a fixed
    # 1.0 s window, discard it, and keep its decoded kinds as separate evidence.
    time.sleep(0.15)
    drain_frames = rd.frames(time.monotonic() + 1.0)
    drain_kinds = {}
    drain_linkloss = []
    for fr, at in drain_frames:
        msgid = fr[7] | (fr[8] << 8) | (fr[9] << 16)
        ln = fr[1]
        k = IDS.get(msgid, str(msgid))
        drain_kinds[k] = drain_kinds.get(k, 0) + 1
        if k == "PAYLOAD_INHIBIT":
            drain_linkloss.append(decode(msgid, fr[10:10 + ln]))
    print("=== initial drain (discarded backlog burst, first 1.0 s) ===")
    print("  drained %d frames: %s" % (len(drain_frames), dict(sorted(drain_kinds.items()))))
    for d in drain_linkloss:
        print("  drain inhibit record: %s" % d)
    print("  bad/resync bytes: %d" % rd.bad)

    # ---- the scripted bomb run ----
    # Request keys are derived from wall-clock time so a re-run on a device that
    # was never rebooted does not collide with the previous run's operation
    # records (the device counts packets and reports for the life of its process
    # and has no reboot path on this fault-off build).
    REQ_BASE = int(time.time() * 1000) & 0x3FFFFFFF
    def op(operation, fn, n):
        return build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                     op_request(operation, 11, fn, 1, REQ_BASE + n))

    step("timesync request (TIMESYNC tc1=0) -> answered from the report clock",
         [build(NAMES["TIMESYNC"], timesync(0, 0x1234))], 1.2)
    step("enumerate: PAYLOAD_INFO wildcard (cmd 512 id 53100, sel 0/0/0)",
         [build(NAMES["COMMAND_LONG"], cmd_long(512, 53100, 0, 0, 0))], 1.5)
    step("catalogue status: REQUEST_MESSAGE id 53107 (sel 0/0/0)",
         [build(NAMES["COMMAND_LONG"], cmd_long(512, 53107, 0, 0, 0))], 1.5)
    step("one-shot state on request: REQUEST_MESSAGE id 53101 fn 1",
         [build(NAMES["COMMAND_LONG"], cmd_long(512, 53101, 11, 1, 0))], 1.5)
    step("one-shot resource on request: REQUEST_MESSAGE id 53102 (wildcard)",
         [build(NAMES["COMMAND_LONG"], cmd_long(512, 53102, 0, 0, 0))], 1.5)
    step("one-shot inhibit on request: REQUEST_MESSAGE id 53103 (wildcard)",
         [build(NAMES["COMMAND_LONG"], cmd_long(512, 53103, 0, 0, 0))], 1.5)
    step("one-shot measurement on request: REQUEST_MESSAGE id 53104 (wildcard)",
         [build(NAMES["COMMAND_LONG"], cmd_long(512, 53104, 0, 0, 0))], 1.5)
    step("arm fn 2 (proximity): per-Function arm -> ARMED + renewal",
         [op(15, 2, 1)], 2.5)
    step("activate fn 2: store already spent -> wrong-state + exhausted",
         [op(60, 2, 2)], 1.5)
    step("install measurement stream rule (cmd 511 id 53104, 0.5s, wildcards)",
         [build(NAMES["COMMAND_LONG"], cmd_long(511, 53104, 500000, 0, 0, 0))], 2.5)
    step("remove measurement rule (cmd 511 id 53104, interval -1, wildcards)",
         [build(NAMES["COMMAND_LONG"], cmd_long(511, 53104, -1.0, 0, 0, 0))], 2.5)

    # ---- summary over the whole capture ----
    print("\n################ SUMMARY ################")
    counts = {}
    for t, msgid, dec in master:
        k = IDS.get(msgid, "id%d" % msgid)
        counts[k] = counts.get(k, 0) + 1
    print("capture span: %.2f s, %d frames total, %d bad/resync" %
          (time.monotonic() - t0, len(master), rd.bad))
    print("message kinds seen (count):")
    for k in sorted(counts):
        print("  %-30s %d" % (k, counts[k]))
    # heartbeat rhythm excluding drain (master already excludes drain)
    if len(hb_times) >= 3:
        gaps = [round(hb_times[i+1]-hb_times[i], 3) for i in range(len(hb_times)-1)]
        print("heartbeat count: %d, intervals: %s" % (len(hb_times), gaps))
    os.close(fd)

if __name__ == "__main__":
    main()
