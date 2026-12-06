"""The session seam: a run driven by inbound frames from a link plus a key
script, with no serial port and no terminal. The observable outputs are the
frames put on the wire, the event and metrics rows recorded, and the exit
status. The serial transport and the terminal renderer sit outside it.
"""
import sys
from collections import namedtuple

import mavlink_military as mav
from catalogue import Catalogue
from clock import realtime_usec
from keymap import lookup
from recording import Recorder

DEFAULT_SYS_ID = 1
DEFAULT_COMP_ID = 0  # MAV_COMP_ID_AUTOPILOT1, standing in for the flight computer

SessionResult = namedtuple(
    "SessionResult", ("exit_status", "sent", "run_dir", "catalogue"))

_ACK_RESULT = {
    0: "ACCEPTED",
    1: "TEMPORARILY_REJECTED",
    2: "DENIED",
    3: "UNSUPPORTED",
    4: "FAILED",
    5: "IN_PROGRESS",
}


def run(link, keys=(), clock=None, out=None, run_dir=None,
        sys_id=DEFAULT_SYS_ID, comp_id=DEFAULT_COMP_ID, interface=None):
    """Drive one session and return what the run produced."""
    clock = clock or realtime_usec
    out = out or sys.stdout
    recorder = Recorder(run_dir, clock)
    mav_out = mav.MAVLink(None, srcSystem=sys_id, srcComponent=comp_id)
    parser = mav.MAVLink(None, srcSystem=sys_id, srcComponent=comp_id)
    catalogue = Catalogue()
    sent = []
    warned_kinds = set()

    def send(msg, key=None):
        frame = msg.pack(mav_out)
        link.write(frame)
        sent.append(bytes(frame))
        recorder.event("tx", msg, frame, key=key)

    # COMMAND_ACK answers only the command, so the pending request labels
    # stand in FIFO order - the order requests were sent is the order their
    # acknowledgements arrive.
    pending = []
    metadata_state = "silent"

    def handle(msg, answered):
        nonlocal metadata_state
        kind = msg.get_type()
        if kind == "PAYLOAD_INFO":
            catalogue.note_info(msg, answered=answered)
        elif kind == "PAYLOAD_STATE":
            catalogue.note_state(msg)
        elif kind == "PAYLOAD_CATALOGUE_STATUS":
            catalogue.note_catalogue_status(msg)
        elif kind == "COMPONENT_METADATA":
            metadata_state = "answered"
        elif kind == "COMMAND_ACK" and pending:
            label = pending.pop(0)
            result = _ACK_RESULT.get(msg.result, msg.result)
            if label == "component metadata" and result not in (
                    "ACCEPTED", "IN_PROGRESS"):
                # The device deliberately has no component-metadata row:
                # a refusal is the expected answer, reported as such.
                metadata_state = "refused"
                out.write("component metadata: refused, COMMAND_ACK "
                          "result=%s (tolerated, not fatal)\n" % result)

    def pump(answered=False):
        while True:
            chunk = link.read()
            if chunk is None:
                return
            for msg in parser.parse_buffer(bytes(chunk)) or []:
                kind = msg.get_type()
                if msg.get_msgbuf()[0] == mav.PROTOCOL_MARKER_V1 and \
                        kind not in warned_kinds:
                    warned_kinds.add(kind)
                    out.write("warning: %s arrived in older wire version "
                              "(MAVLink v1)\n" % kind)
                recorder.event("rx", msg, msg.get_msgbuf())
                handle(msg, answered)

    send(mav_out.heartbeat_encode(mav.MAV_TYPE_QUADROTOR,
                                  mav.MAV_AUTOPILOT_GENERIC, 0, 0,
                                  mav.MAV_STATE_ACTIVE))
    # Whatever is already buffered greeted us on its own: PAYLOAD_INFO in
    # this drain is unsolicited, the rung-two evidence.
    pump()

    # Discovery, in the dialect's documented order: component metadata,
    # catalogue status, then PAYLOAD_INFO for all Functions. Every spare
    # goes out as zero: a NaN spare is refused with MAV_RESULT_DENIED.
    def request_message(msg_id, label):
        pending.append(label)
        return mav_out.command_long_encode(
            0, 0, mav.MAV_CMD_REQUEST_MESSAGE, 0,
            float(msg_id), 0.0, 0.0, 0.0, 0.0, 0.0, 0.0)

    send(request_message(mav.MAVLINK_MSG_ID_COMPONENT_METADATA,
                         "component metadata"))
    send(request_message(mav.MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
                         "catalogue status"))
    send(request_message(mav.MAVLINK_MSG_ID_PAYLOAD_INFO, "payload info"))
    pump(answered=True)

    catalogue.resolve_rung()
    catalogue.print(out)
    recorder.metric({
        "metric": "discovery",
        "rung": catalogue.rung,
        "metadata": metadata_state,
        "descriptor_revision": catalogue.descriptor_revision,
        "catalogue_state": catalogue.catalogue_state,
        "function_count": len(catalogue.rows),
    })

    for key in keys:
        action = lookup(key)
        if action == "quit":
            break
        if action is None:
            out.write("key '%s' is not mapped yet\n" % key)
        pump()

    recorder.close()
    return SessionResult(exit_status=0, sent=sent, run_dir=recorder.path,
                         catalogue=catalogue)
