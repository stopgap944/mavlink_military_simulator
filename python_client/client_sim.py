#!/usr/bin/env python3
"""Bench Client for the payload manager: the startup plan as code.

Stdlib only at run time. The vendored mavlink_military module (regenerated
from the two pinned dialect checkouts, scripts/generate_dialect.sh pins) needs
struct alone; this script adds os/select/termios/time/glob. No pymavlink.

Startup chain (every wait bounded, exit code 0 = the whole chain completed):

    drain the CDC backlog
    -> heartbeat greeting, wait for the device heartbeat
    -> MAV_CMD_REQUEST_MESSAGE(PAYLOAD_CATALOGUE_STATUS)
    -> MAV_CMD_REQUEST_MESSAGE(COMPONENT_METADATA), refusal OR silence accepted
    -> MAV_CMD_REQUEST_MESSAGE(PAYLOAD_INFO) wildcard, build the catalogue
    -> read the resource pool (PAYLOAD_RESOURCE query, informational)
    -> PAYLOAD_OPERATION_REQUEST operation=NONE epoch=0 probe: success is NOT
       expected; adopt current_instance_epoch from the refusal
    -> deliberate epoch-0 ARM: post-pass firmware refuses it STALE_INSTANCE
    -> named-epoch re-probe: must not come back STALE_INSTANCE
    -> MAV_CMD_SET_MESSAGE_INTERVAL(PAYLOAD_STATE) 50 Hz, with a
       TEMPORARILY_REJECTED fallback to 10 Hz
    -> rate measurement: measured vs installed, never asserted (the device
       main loop ticks at 100 ms, so ~10 Hz per Function is the ceiling)
    -> rule removal (interval -1)

Wire rule kept to the letter: a MAV_CMD_REQUEST_MESSAGE carries ZERO in its
unused parameters, parameter 5 included (the selector table fixes 5 and 6 at
zero for a query; only MAV_CMD_SET_MESSAGE_INTERVAL's parameter 6 may be NaN,
and PAYLOAD_CATALOGUE_STATUS carries its correlation key in 4 and 5). The
firmware answers a query with a NaN in a spare with MAV_RESULT_DENIED and
sends nothing (lib/payload_manager/payload_manager.c, param_is_zero). pymavlink
defaults unused parameters to NaN, so this client hand-packs every frame.

Usage:
    python3 client_sim.py            # full startup against the board
    python3 client_sim.py --check    # offline encode/decode self-check, no port
    python3 client_sim.py --port PATH
"""
import glob
import os
import re
import select
import struct
import sys
import termios
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import mavlink_military as mav  # noqa: E402  (vendored, generated, struct-only)

try:
    MAVError = mav.MAVError
except AttributeError:  # pragma: no cover - older generator
    MAVError = Exception

PORT = "/dev/cu.usbmodem101"
if not os.path.exists(PORT):
    # macOS renames the CDC-ACM node after a re-flash (the recorded name is a
    # preference, not a fact), same fallback as
    # .scratch/payload-protocol-conformance/bench_capture_base.py.
    _found = sorted(glob.glob("/dev/cu.usbmodem*"))
    if _found:
        PORT = _found[0]

CLIENT_SYS, CLIENT_COMP = 1, 0
DEV_SYS, DEV_COMP = 2, 190

STX = 0xFD
MSG = {
    "HEARTBEAT": mav.MAVLINK_MSG_ID_HEARTBEAT,
    "COMMAND_ACK": mav.MAVLINK_MSG_ID_COMMAND_ACK,
    "COMMAND_LONG": mav.MAVLINK_MSG_ID_COMMAND_LONG,
    "COMPONENT_METADATA": mav.MAVLINK_MSG_ID_COMPONENT_METADATA,
    "PAYLOAD_CATALOGUE_STATUS": mav.MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
    "PAYLOAD_INFO": mav.MAVLINK_MSG_ID_PAYLOAD_INFO,
    "PAYLOAD_RESOURCE": mav.MAVLINK_MSG_ID_PAYLOAD_RESOURCE,
    "PAYLOAD_STATE": mav.MAVLINK_MSG_ID_PAYLOAD_STATE,
    "PAYLOAD_OPERATION_REQUEST": mav.MAVLINK_MSG_ID_PAYLOAD_OPERATION_REQUEST,
    "PAYLOAD_OPERATION_STATUS": mav.MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS,
}
CMD_REQUEST_MESSAGE = mav.MAV_CMD_REQUEST_MESSAGE    # 512
CMD_SET_MESSAGE_INTERVAL = mav.MAV_CMD_SET_MESSAGE_INTERVAL  # 511
OP_NONE = mav.PAYLOAD_OPERATION_NONE                 # 0
OP_ARM = mav.PAYLOAD_OPERATION_ARM                   # 15

ACK_RESULT = {0: "ACCEPTED", 1: "TEMPORARILY_REJECTED", 2: "DENIED",
              3: "UNSUPPORTED", 4: "FAILED", 5: "IN_PROGRESS", 6: "CANCELLED",
              7: "COMMAND_LONG_ONLY", 8: "COMMAND_INT_ONLY"}

# ---- crc_extra straight from the generated module (never hard-coded) ----
CRC_EXTRA = {}
for _name, _cls in list(vars(mav).items()):
    _m = re.fullmatch(r"MAVLink_(\w+)_message", _name)
    if isinstance(_cls, type) and _m and getattr(_cls, "crc_extra", None) is not None \
            and _cls is not getattr(mav, "MAVLink_message", None):
        CRC_EXTRA[getattr(mav, "MAVLINK_MSG_ID_" + _m.group(1).upper(), None)] = \
            _cls.crc_extra
CRC_EXTRA.pop(None, None)

_seq = [0]


def crc16(frame_bytes, crc_extra):
    """CRC-16/MCRF4XX over the frame body plus the message's crc_extra."""
    crc = 0xFFFF
    for b in frame_bytes:
        t = b ^ (crc & 0xFF)
        t = (t ^ ((t << 4) & 0xFF)) & 0xFF
        crc = ((crc >> 8) ^ (t << 8) ^ (t << 3) ^ (t >> 4)) & 0xFFFF
    t = crc_extra ^ (crc & 0xFF)
    t = (t ^ ((t << 4) & 0xFF)) & 0xFF
    return ((crc >> 8) ^ (t << 8) ^ (t << 3) ^ (t >> 4)) & 0xFFFF


def frame(msg_id, payload):
    s = _seq[0] & 0xFF
    _seq[0] += 1
    body = bytes([len(payload), 0, 0, s, CLIENT_SYS, CLIENT_COMP,
                  msg_id & 0xFF, (msg_id >> 8) & 0xFF, (msg_id >> 16) & 0xFF]) \
        + payload
    crc = crc16(body, CRC_EXTRA[msg_id])
    return bytes([STX]) + body + bytes([crc & 0xFF, (crc >> 8) & 0xFF])


def f_heartbeat():
    return frame(MSG["HEARTBEAT"], struct.pack(
        "<IBBHI", mav.MAV_TYPE_QUADROTOR, mav.MAV_AUTOPILOT_GENERIC, 0, 0,
        mav.MAV_STATE_ACTIVE))


def f_cmd_long(command, p1=0, p2=0, p3=0, p4=0, p5=0, p6=0, p7=0):
    # Unused parameters are 0.0, never NaN: a query's spares are fixed at zero.
    fl = struct.pack("<7f", float(p1), float(p2), float(p3), float(p4),
                     float(p5), float(p6), float(p7))
    return frame(MSG["COMMAND_LONG"],
                 fl + struct.pack("<HBBB", command, DEV_SYS, DEV_COMP, 0))


def f_request_message(msg_id, p2=0, p3=0, p4=0, p5=0):
    return f_cmd_long(CMD_REQUEST_MESSAGE, msg_id, p2, p3, p4, p5, 0, 0)


def f_set_interval(msg_id, interval_usec, p3=0, p4=0, p5=0):
    return f_cmd_long(CMD_SET_MESSAGE_INTERVAL, msg_id, interval_usec,
                      p3, p4, p5, 0, 0)


def f_op_request(operation, instance_epoch, request_id, session_id,
                 payload_id, function_id, valid_for_msec=1000):
    b = bytearray(115)
    struct.pack_into("<Q", b, 0, int(time.monotonic() * 1e6)
                     & 0xFFFFFFFFFFFFFFFF)
    struct.pack_into("<Q", b, 8, instance_epoch)
    struct.pack_into("<I", b, 16, request_id)
    struct.pack_into("<I", b, 20, session_id)
    struct.pack_into("<I", b, 24, valid_for_msec)
    struct.pack_into("<I", b, 28, 0)                # descriptor_revision
    struct.pack_into("<H", b, 32, payload_id)
    struct.pack_into("<H", b, 34, function_id)
    struct.pack_into("<4H", b, 36, 0, 0, 0, 0)      # profile/action/property/binding
    b[44] = 0                                       # input_len
    b[45] = DEV_SYS
    b[46] = DEV_COMP
    b[47] = CLIENT_SYS
    b[48] = CLIENT_COMP
    b[49] = 51                                      # time_basis INSTANCE_MONOTONIC
    b[50] = operation
    return frame(MSG["PAYLOAD_OPERATION_REQUEST"], bytes(b))


class StartupFail(Exception):
    pass


class Link(object):
    """Raw CDC-ACM link: termios raw like open_port() in bench_capture_base.py
    (the CDC-ACM link ignores the nominal baud), frames CRC-checked by the
    generated module, so a wrong crc_extra in the vendored module fails here
    on a real frame rather than quietly passing."""

    def __init__(self, port):
        self.port = port
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY)
        attrs = termios.tcgetattr(self.fd)
        cflag = (attrs[2] | termios.CREAD | termios.CLOCAL | termios.CS8) \
            & ~termios.PARENB
        termios.tcsetattr(self.fd, termios.TCSANOW,
                          [0, 0, cflag, 0, termios.B9600, termios.B9600,
                           attrs[6]])
        termios.tcflush(self.fd, termios.TCIOFLUSH)
        self.mav = mav.MAVLink(None, srcSystem=CLIENT_SYS,
                               srcComponent=CLIENT_COMP)
        self.buf = b""
        self.bad = 0
        self.last_hb = 0.0
        self.hb_sent = 0

    def close(self):
        os.close(self.fd)

    def send(self, *frames_):
        os.write(self.fd, b"".join(frames_))

    def beat(self):
        """1 Hz client heartbeat, on every collect wake-up."""
        if time.monotonic() - self.last_hb >= 1.0:
            self.send(f_heartbeat())
            self.last_hb = time.monotonic()
            self.hb_sent += 1
            return True
        return False

    def _frame_now(self):
        """One complete inbound frame, CRC-checked and decoded by the
        generated module (a wrong crc_extra in the vendored module fails here
        on a real frame); the module's parser drops the frame source, so the
        header is read here and attached as from_sys/from_comp."""
        while True:
            i = self.buf.find(bytes([STX]))
            if i < 0:
                self.bad += len(self.buf)
                self.buf = b""
                return None
            if i > 0:
                self.bad += i
                self.buf = self.buf[i:]
            if len(self.buf) < 2:
                return None
            flen = 12 + self.buf[1]
            if len(self.buf) < flen:
                return None
            raw = self.buf[:flen]
            try:
                msg = self.mav.decode(bytearray(raw))
            except MAVError:
                msg = None
            if msg is not None:
                self.buf = self.buf[flen:]
                msg.from_sys = raw[5]
                msg.from_comp = raw[6]
                return msg
            self.bad += 1
            self.buf = self.buf[1:]

    def _fill(self, timeout=0.2):
        r, _, _ = select.select([self.fd], [], [], timeout)
        if r:
            self.buf += os.read(self.fd, 65536)

    def wait(self, seconds, pred=None):
        """Bounded wait for one frame matching pred (default: any).
        Returns the frame or None; never blocks past the deadline."""
        deadline = time.monotonic() + seconds
        while True:
            msg = self._frame_now()
            if msg is not None and (pred is None or pred(msg)):
                return msg
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return None
            self._fill()

    def collect(self, frames_, seconds, pred=None):
        """Send frames_, gather until pred is satisfied or the bounded window
        closes. Returns [(t, msg)]."""
        t0 = time.monotonic()
        if frames_:
            self.send(*frames_)
        out = []
        while True:
            self.beat()
            msg = self._frame_now()
            if msg is not None:
                out.append((time.monotonic() - t0, msg))
                if pred is not None and pred(out):
                    return out
                continue
            remaining = t0 + seconds - time.monotonic()
            if remaining <= 0:
                return out
            self._fill()


# ---- printing helpers ----
def kind_of(msg):
    t = msg.get_type()
    if t == "UNKNOWN":
        return "id%d" % msg.get_msgId() if hasattr(msg, "get_msgId") else "unknown"
    return t


def census(got):
    counts = {}
    for _t, m in got:
        k = kind_of(m)
        counts[k] = counts.get(k, 0) + 1
    return dict(sorted(counts.items()))


def text_of(msg):
    k = kind_of(msg)
    if k == "COMMAND_ACK":
        return "cmd=%d result=%s tgt=(%d,%d)" % (
            msg.command, ACK_RESULT.get(msg.result, msg.result),
            msg.target_system, msg.target_component)
    if k == "HEARTBEAT":
        return "custom_mode=%d status=%d" % (msg.custom_mode, msg.system_status)
    if k == "PAYLOAD_CATALOGUE_STATUS":
        return ("manager_epoch=%d payloads=%d functions=%d state=%d "
                "req=%d sess=%d" % (msg.manager_epoch, msg.payload_count,
                                    msg.function_count, msg.catalogue_state,
                                    msg.request_id, msg.session_id))
    if k == "PAYLOAD_INFO":
        return "pl=%d fn=%d caps=0x%x pattern=%d epoch=%d %s/%s" % (
            msg.payload_id, msg.function_id, msg.capability_flags,
            msg.activation_pattern, msg.instance_epoch,
            str(msg.payload_label).strip("\x00"),
            str(msg.function_label).strip("\x00"))
    if k == "PAYLOAD_RESOURCE":
        return "res=%d remaining=%d capacity=%d state=%d" % (
            msg.resource_id, msg.remaining_count, msg.capacity,
            msg.resource_state)
    if k == "PAYLOAD_OPERATION_STATUS":
        return ("op=%d stage=%d result=%d req=%d sess=%d redep=%d curep=%d"
                % (msg.operation, msg.stage, msg.result, msg.request_id,
                   msg.session_id, msg.requested_instance_epoch,
                   msg.current_instance_epoch))
    return ""


DETAIL_KINDS = {"COMMAND_ACK", "PAYLOAD_CATALOGUE_STATUS", "PAYLOAD_INFO",
                "PAYLOAD_RESOURCE", "PAYLOAD_OPERATION_STATUS"}


def log_step(link, label, frames_, seconds, pred=None):
    got = link.collect(frames_, seconds, pred=pred)
    print("-- %s: %d frame(s) in %.1f s window %s"
          % (label, len(got), seconds, census(got)))
    for _t, m in got:
        if kind_of(m) in DETAIL_KINDS:
            print("   %s %s" % (kind_of(m), text_of(m)))
    return got


def ack_for(got, command):
    for _t, m in got:
        if kind_of(m) == "COMMAND_ACK" and m.command == command:
            return m
    return None


# ---- the startup chain ----
def run_startup(link, rates=(50, 10)):
    t_start = time.monotonic()

    # 1. Drain the CDC backlog burst the port open pushes at us.
    got = link.collect((), 1.0)
    print("== opened %s, drained %d backlog frame(s): %s (bad bytes: %d)"
          % (link.port, len(got), census(got), link.bad))

    # 2. Heartbeat greeting, then wait (bounded) for the device heartbeat.
    link.send(f_heartbeat())
    link.last_hb = time.monotonic()
    link.hb_sent += 1
    hb = link.wait(5.0, pred=lambda m: kind_of(m) == "HEARTBEAT"
                   and getattr(m, "from_sys", None) == DEV_SYS
                   and getattr(m, "from_comp", None) == DEV_COMP)
    if hb is None:
        raise StartupFail("no device heartbeat from sys %d comp %d in 5 s"
                          % (DEV_SYS, DEV_COMP))
    print("== device heartbeat seen: sys=%d comp=%d %s"
          % (hb.from_sys, hb.from_comp, text_of(hb)))

    # 3. Catalogue status (correlation key in parameters 4 and 5).
    got = log_step(link, "REQUEST_MESSAGE PAYLOAD_CATALOGUE_STATUS",
                   (f_request_message(MSG["PAYLOAD_CATALOGUE_STATUS"],
                                      0, 0, 1, 7),),
                   2.0)
    if not any(kind_of(m) == "PAYLOAD_CATALOGUE_STATUS" for _t, m in got):
        raise StartupFail("PAYLOAD_CATALOGUE_STATUS query answered nothing "
                          "in 2.0 s: %s" % census(got))

    # 4. Component metadata: refusal OR silence, both fine, wait bounded.
    got = log_step(link, "REQUEST_MESSAGE COMPONENT_METADATA",
                   (f_request_message(MSG["COMPONENT_METADATA"]),),
                   2.0)
    ack = ack_for(got, CMD_REQUEST_MESSAGE)
    if any(kind_of(m) == "COMPONENT_METADATA" for _t, m in got):
        print("   component metadata answered with the message itself")
    elif ack is not None:
        print("   component metadata answer: %s (refusal accepted)"
              % ACK_RESULT.get(ack.result, ack.result))
    else:
        print("   component metadata: silence (accepted)")

    # 5. PAYLOAD_INFO wildcard -> the catalogue.
    got = log_step(link, "REQUEST_MESSAGE PAYLOAD_INFO (wildcard)",
                   (f_request_message(MSG["PAYLOAD_INFO"]),),
                   2.0)
    catalogue = {}
    epoch = 0
    for _t, m in got:
        if kind_of(m) == "PAYLOAD_INFO":
            catalogue[m.function_id] = m
            epoch = max(epoch, m.instance_epoch)
    if not catalogue:
        raise StartupFail("PAYLOAD_INFO wildcard returned no PAYLOAD_INFO in "
                          "2.0 s: %s" % census(got))
    print("   catalogue built: %d Function(s), payload %d, instance epoch %d"
          % (len(catalogue), next(iter(catalogue.values())).payload_id, epoch))

    # 6. Read the resource pool rather than assuming capacity.
    got = log_step(link, "REQUEST_MESSAGE PAYLOAD_RESOURCE (wildcard)",
                   (f_request_message(MSG["PAYLOAD_RESOURCE"]),),
                   2.0)
    pool = [m for _t, m in got if kind_of(m) == "PAYLOAD_RESOURCE"]
    if pool:
        p = pool[-1]
        print("   pool reads: remaining %d of capacity %d, state %d"
              % (p.remaining_count, p.capacity, p.resource_state))
    else:
        print("   pool reads: no PAYLOAD_RESOURCE answered the query (%s)"
              % census(got))

    # 7. operation-NONE probe. Success is NOT expected; the answer names the
    #    current instance epoch, which we adopt. An operation request names a
    #    Function (a wildcard function_id matches none and is dropped
    #    silently), so probe the first catalogued one.
    fn = sorted(catalogue)[0]
    pl = catalogue[fn].payload_id
    probe_id = 1
    got = log_step(link, "probe: PAYLOAD_OPERATION_REQUEST operation=NONE "
                   "epoch=0 payload=%d function=%d" % (pl, fn),
                   (f_op_request(OP_NONE, 0, probe_id, 7, pl, fn),),
                   2.0)
    statuses = [m for _t, m in got if kind_of(m) == "PAYLOAD_OPERATION_STATUS"
                and m.request_id == probe_id]
    if not statuses:
        if epoch == 0:
            raise StartupFail("NONE probe unanswered in 2.0 s and no catalogue "
                              "epoch to adopt: %s" % census(got))
        print("   NONE probe unanswered; keeping the catalogue epoch %d" % epoch)
    else:
        st = statuses[-1]
        print("   probe answered stage=%d result=%d (success NOT expected); "
              "current_instance_epoch=%d" % (st.stage, st.result,
                                             st.current_instance_epoch))
        if st.stage == 90 and st.result == 51:  # REJECTED / UNSUPPORTED
            print("   post-pass refusal as expected")
        else:
            print("   note: expected post-pass stage=REJECTED(90) "
                  "result=UNSUPPORTED(51)")
        if st.current_instance_epoch:
            epoch = st.current_instance_epoch
    if not epoch:
        raise StartupFail("no instance epoch learned from probe or catalogue")

    # 8. Deliberate epoch-0 request: the post-pass firmware refuses it
    #    STALE_INSTANCE (a generic stop is the documented exception, so use
    #    ARM, which step 8 refuses before anything can run).
    arm_id = 2
    got = log_step(link, "epoch-0 ARM demo: payload=%d function=%d" % (pl, fn),
                   (f_op_request(OP_ARM, 0, arm_id, 7, pl, fn),),
                   2.0)
    statuses = [m for _t, m in got if kind_of(m) == "PAYLOAD_OPERATION_STATUS"
                and m.request_id == arm_id]
    if statuses:
        st = statuses[-1]
        if st.result == 85:  # STALE_INSTANCE
            print("   epoch-0 request refused STALE_INSTANCE as expected; "
                  "current_instance_epoch=%d" % st.current_instance_epoch)
        else:
            print("   note: epoch-0 request answered stage=%d result=%d, "
                  "expected STALE_INSTANCE(85)" % (st.stage, st.result))
    else:
        print("   note: epoch-0 ARM demo unanswered in 2.0 s: %s" % census(got))

    # 9. Named-epoch re-probe: must not come back STALE_INSTANCE.
    reprobe_id = 3
    got = log_step(link, "re-probe: operation=NONE epoch=%d (adopted)" % epoch,
                   (f_op_request(OP_NONE, epoch, reprobe_id, 7, pl, fn),),
                   2.0)
    statuses = [m for _t, m in got if kind_of(m) == "PAYLOAD_OPERATION_STATUS"
                and m.request_id == reprobe_id]
    if not statuses:
        raise StartupFail("named-epoch re-probe unanswered in 2.0 s: %s"
                          % census(got))
    st = statuses[-1]
    if st.result == 85:
        raise StartupFail("named-epoch re-probe came back STALE_INSTANCE: the "
                          "adopted epoch %d is not current" % epoch)
    print("   named-epoch request stage=%d result=%d -> not stale: Instance "
          "named correctly" % (st.stage, st.result))

    # 10. Stream rule: PAYLOAD_STATE at 50 Hz, TEMPORARILY_REJECTED falls
    #     back to 10 Hz. param5 (spare for this command) stays 0.
    installed = None
    for hz in rates:
        interval = int(1e6 / hz)
        ack = None
        for _try in range(2):  # resend once only if the ack never arrived
            link.send(f_set_interval(MSG["PAYLOAD_STATE"], interval))
            got = link.collect((), 2.0)
            ack = ack_for(got, CMD_SET_MESSAGE_INTERVAL)
            if ack is not None:
                break
            print("   SET_MESSAGE_INTERVAL %d Hz: no COMMAND_ACK in 2.0 s, "
                  "resending once" % hz)
        if ack is None:
            raise StartupFail("SET_MESSAGE_INTERVAL PAYLOAD_STATE %d Hz never "
                              "acknowledged" % hz)
        result = ACK_RESULT.get(ack.result, ack.result)
        print("-- SET_MESSAGE_INTERVAL PAYLOAD_STATE %d us (%d Hz): %s"
              % (interval, hz, result))
        if ack.result == 0:
            installed = hz
            break
        if ack.result == 1:
            print("   TEMPORARILY_REJECTED handled by the fallback ladder")
            continue
        raise StartupFail("SET_MESSAGE_INTERVAL PAYLOAD_STATE refused with %s"
                          % result)
    if installed is None:
        raise StartupFail("no stream rate installed (50 Hz and 10 Hz both "
                          "refused)")

    # 11. Rate measurement: measured vs installed. The device main loop
    #     ticks at 100 ms, so ~10 Hz per Function is the board's ceiling;
    #     report, never assert.
    measure_window = 4.0
    got = link.collect((), measure_window)
    per_fn = {}
    for _t, m in got:
        if kind_of(m) == "PAYLOAD_STATE":
            per_fn[m.function_id] = per_fn.get(m.function_id, 0) + 1
    for fn_id in sorted(per_fn):
        hz = per_fn[fn_id] / measure_window
        print("   fn %d: %d PAYLOAD_STATE in %.1f s -> %.1f Hz "
              "(installed %.0f Hz)" % (fn_id, per_fn[fn_id], measure_window,
                                       hz, installed))
    if not per_fn:
        raise StartupFail("rule installed but zero PAYLOAD_STATE in the %.1f s "
                          "measurement window" % measure_window)
    print("   measured vs installed reported, not asserted (100 ms main-loop "
          "tick caps ~10 Hz per Function)")

    # 12. Rule removal, interval -1.
    got = log_step(link, "remove rule (interval -1)",
                   (f_set_interval(MSG["PAYLOAD_STATE"], -1),), 1.5)
    ack = ack_for(got, CMD_SET_MESSAGE_INTERVAL)
    if ack is None:
        raise StartupFail("rule removal unacknowledged in 1.5 s: %s"
                          % census(got))
    if ack.result != 0:
        raise StartupFail("rule removal answered %s, expected ACCEPTED"
                          % ACK_RESULT.get(ack.result, ack.result))

    print("== startup complete in %.1f s: %d client heartbeat(s) sent, "
          "bad bytes: %d" % (time.monotonic() - t_start, link.hb_sent,
                             link.bad))


# ---- offline self-check ----
def self_check():
    print("== client_sim --check: offline encode/decode, no port")
    missing = [n for n, i in MSG.items() if i is None]
    if missing:
        raise StartupFail("named messages absent from the dialect: %s"
                          % missing)
    print("   %d message types in the vendored dialect; every named message "
          "resolves, e.g. PAYLOAD_STATE=%d crc_extra=%d, COMMAND_LONG=%d "
          "crc_extra=%d" % (len(CRC_EXTRA), MSG["PAYLOAD_STATE"],
                            CRC_EXTRA[MSG["PAYLOAD_STATE"]],
                            MSG["COMMAND_LONG"], CRC_EXTRA[MSG["COMMAND_LONG"]]))

    c_dir = os.path.normpath(os.path.join(HERE, "..", "deps", "generated",
                                          "include"))
    if os.path.isdir(c_dir):
        c_crc = {}
        for path in glob.glob(c_dir + "/**/*.h", recursive=True):
            with open(path, "r", errors="ignore") as fh:
                for line in fh:
                    m = re.match(r"#define MAVLINK_MSG_ID_(\w+)_CRC\s+(\d+)",
                                 line)
                    if m:
                        c_crc[m.group(1)] = int(m.group(2))
        bad = []
        for name, cls in list(vars(mav).items()):
            m = re.fullmatch(r"MAVLink_(\w+)_message", name)
            bare = m.group(1).upper() if m else None
            if bare in c_crc and isinstance(cls, type) \
                    and getattr(cls, "crc_extra", None) is not None:
                if cls.crc_extra != c_crc[bare]:
                    bad.append((bare, cls.crc_extra, c_crc[bare]))
        if bad:
            raise StartupFail("crc_extra disagrees with the C headers: %s"
                              % bad)
        print("   crc_extra agrees with the generated C headers for every "
              "shared message")
    else:
        print("   (no deps/generated headers present; C cross-check skipped)")

    parser = mav.MAVLink(None, srcSystem=CLIENT_SYS, srcComponent=CLIENT_COMP)
    samples = [
        ("HEARTBEAT greeting", f_heartbeat()),
        ("REQUEST_MESSAGE PAYLOAD_CATALOGUE_STATUS (key in p4/p5)",
         f_request_message(MSG["PAYLOAD_CATALOGUE_STATUS"], 0, 0, 1, 7)),
        ("REQUEST_MESSAGE PAYLOAD_INFO wildcard",
         f_request_message(MSG["PAYLOAD_INFO"])),
        ("SET_MESSAGE_INTERVAL PAYLOAD_STATE 50 Hz",
         f_set_interval(MSG["PAYLOAD_STATE"], 20000)),
        ("SET_MESSAGE_INTERVAL remove (-1)",
         f_set_interval(MSG["PAYLOAD_STATE"], -1)),
        ("operation-NONE probe", f_op_request(OP_NONE, 0, 1, 7, 0, 0)),
        ("epoch-0 ARM demo", f_op_request(OP_ARM, 0, 2, 7, 11, 1)),
    ]
    for label, fr in samples:
        msg = decode_one(fr, parser)
        print("   %-52s -> %s ok" % (label, kind_of(msg)))
    # The zero-spare rule, verified on the bytes actually sent:
    fr = f_request_message(MSG["PAYLOAD_INFO"])
    params = struct.unpack_from("<7f", fr, 10)
    if any(p != 0.0 for p in params[1:5]):
        raise StartupFail("REQUEST_MESSAGE spares are not zero on the wire: %s"
                          % params)
    print("   REQUEST_MESSAGE unused parameters ride at 0.0, parameter 5 "
          "included (pymavlink's NaN default would be DENIED): %s" % (params,))
    print("== self-check passed")


def decode_one(fr, parser=None):
    parser = parser or mav.MAVLink(None, srcSystem=CLIENT_SYS,
                                   srcComponent=CLIENT_COMP)
    msgs = parser.parse_buffer(fr)
    msg = msgs[-1] if msgs else None
    if msg is None or type(msg).__name__ == "MAVLink_bad_data":
        raise StartupFail("round-trip decode of a packed frame failed")
    return msg


def main(argv):
    port = PORT
    rates = (50, 10)
    if "--fallback-demo" in argv:
        # 60 Hz over a 4-record wildcard inventory is 240 fps against the
        # row's 200 fps budget: it must answer TEMPORARILY_REJECTED live,
        # and the ladder falls 60 -> 50 -> 10.
        rates = (60, 50, 10)
        argv.remove("--fallback-demo")
    if "--check" in argv:
        try:
            self_check()
            return 0
        except (StartupFail, Exception) as e:  # noqa: BLE001
            print("== self-check FAILED: %s" % e)
            return 1
    argv = argv[1:]
    if argv[:1] == ["--port"] and len(argv) > 1:
        port = argv[1]
    link = Link(port)
    try:
        run_startup(link, rates)
        return 0
    except StartupFail as e:
        print("== startup FAILED: %s" % e)
        return 1
    except Exception as e:  # noqa: BLE001
        print("== startup FAILED (%s): %s" % (type(e).__name__, e))
        return 1
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
