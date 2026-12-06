"""The offline self-check: what `--check` runs with no board attached.

Six areas, each a claim - encode, decode, the discovery ladder, the key map,
the clock math and the record format - written in the shape the bench captures
use: one labelled observation per claim, counted at the end so a run reads as
"14 claims, 0 failures" rather than as a wall of text.

Nothing here opens a port, so the check runs on a machine with nothing plugged
in, and in a fresh worktree where the only generated thing present is the
Python dialect itself.
"""
import json
import os
import struct
import sys
import tempfile

from bench_client import mavlink_military as mav
from bench_client.catalogue import Catalogue
from bench_client.clock import best_estimate, estimate_offset
from bench_client.keymap import KEYS, Action, legend, lookup
from bench_client import operations
from bench_client.recording import Recorder, stamp_usec
from bench_client.streams import StreamRules, rule_command

DEV = (2, 190)
CLIENT = (1, 0)

# The raw observation set: what one line of the event record holds.
RAW_KEYS = {"seq", "t_usec", "dir", "msg", "key", "fields", "hex"}


class SelfCheckFail(Exception):
    """One claim that did not hold, named by the area that made it."""

    def __init__(self, area, detail):
        Exception.__init__(self, "%s: %s" % (area, detail))
        self.area = area
        self.detail = detail


class Claims:
    """The running count and print of one self-check: a claim is an
    observation about the wire or the record, and each one is stated once."""

    def __init__(self, out):
        self.out = out
        self.count = 0

    def note(self, area, observation):
        self.count += 1
        self.out.write("   %-18s %s\n" % (area, observation))

    def is_equal(self, area, observation, actual, expected):
        if actual != expected:
            raise SelfCheckFail(area, "%s: got %r, want %r"
                                % (observation, actual, expected))
        self.note(area, "%s: %s" % (observation, actual))

    def holds(self, area, observation, condition):
        if not condition:
            raise SelfCheckFail(area, "%s: it did not hold" % observation)
        self.note(area, observation)


def _client_link():
    return mav.MAVLink(None, srcSystem=CLIENT[0], srcComponent=CLIENT[1])


def _device_link():
    return mav.MAVLink(None, srcSystem=DEV[0], srcComponent=DEV[1])


def _bare_frame(message_id, payload=b"\x01\x02\x03"):
    """A v2 frame carrying a message id the dialect has no row for, built by
    hand because no crc_extra is known for it."""
    return bytes([mav.PROTOCOL_MARKER_V2, len(payload), 0, 0, 7, DEV[0],
                  DEV[1], message_id & 0xFF, (message_id >> 8) & 0xFF,
                  0]) + payload + bytes([0, 0])


def _payload_info(payload_id=12, function_id=1):
    return mav.MAVLink_payload_info_message(
        observation_time_usec=0, instance_epoch=1, time_uncertainty_usec=0,
        descriptor_revision=0, capability_flags=511, payload_id=payload_id,
        function_id=function_id, function_type=502,
        original_system_id=DEV[0], original_component_id=DEV[1], time_basis=51,
        payload_category=0, activation_pattern=51, payload_label=b"dropper",
        function_label=b"release")


def _payload_state(payload_id=12, function_id=1):
    return mav.MAVLink_payload_state_message(
        observation_time_usec=0, instance_epoch=1, report_sequence=1,
        valid_for_msec=1000, time_uncertainty_usec=0, payload_id=payload_id,
        function_id=function_id, original_system_id=DEV[0],
        original_component_id=DEV[1], time_basis=51, availability=0,
        activation_state=0, health=0, data_quality=0, change_source=0,
        change_requester_system_id=0, change_requester_component_id=0,
        self_activation=0)


def check_encode(claims, run_dir=None):
    """Encode, including the spare-parameter rule the firmware refuses a NaN
    under."""
    request = bytes(operations.operation_request(
        1, "ARM", 12, 1, 1, 0, DEV, CLIENT, 1000).pack(_client_link()))
    claims.is_equal("encode", "PAYLOAD_OPERATION_REQUEST packs on the v2 "
                              "marker", request[0], mav.PROTOCOL_MARKER_V2)
    claims.is_equal("encode", "and carries its message id",
                    request[7] | (request[8] << 8),
                    mav.MAVLINK_MSG_ID_PAYLOAD_OPERATION_REQUEST)
    query = _query_frame(mav.MAVLINK_MSG_ID_PAYLOAD_STATE)
    claims.is_equal("encode", "a request-message query carries zero in every "
                              "spare",
                    struct.unpack_from("<7f", query, 10)[1:], (0.0,) * 6)
    rule = _rule_frame()
    claims.is_equal("encode", "a Stream rule carries zero in every selector "
                              "spare too",
                    struct.unpack_from("<7f", rule, 10)[2:], (0.0,) * 5)


def _rule_frame():
    """The Stream rule install the session puts on the wire."""
    rules = StreamRules()
    return bytes(rule_command(rules.install("PAYLOAD_STATE", 20_000), DEV)
                 .pack(_client_link()))


def _query_frame(message_id):
    return bytes(_client_link().command_long_encode(
        0, 0, mav.MAV_CMD_REQUEST_MESSAGE, 0, float(message_id),
        0.0, 0.0, 0.0, 0.0, 0.0, 0.0).pack(_client_link()))


def check_decode(claims, run_dir=None):
    """Decode, including a message this build has no row for."""
    parser = _device_link()
    frames = bytes(operations.operation_request(
        1, "ARM", 12, 1, 1, 0, DEV, CLIENT, 1000).pack(_client_link()))
    decoded = parser.parse_buffer(frames)
    claims.is_equal("decode", "an operation request round-trips through the "
                              "dialect", decoded[0].get_type(),
                    "PAYLOAD_OPERATION_REQUEST")
    claims.is_equal("decode", "and keeps the Function it names",
                    decoded[0].function_id, 1)
    unread = parser.parse_buffer(_bare_frame(3))
    claims.is_equal("decode", "an id with no row in this dialect is handed up "
                              "unread", unread[0].get_type(), "UNKNOWN_3")
    heartbeat = _device_link().heartbeat_encode(0, 8, 0, 0, 4)
    claims.is_equal("decode", "a heartbeat from the device decodes",
                    parser.parse_buffer(bytes(heartbeat.pack(_device_link()))
                                        )[0].get_type(), "HEARTBEAT")


def check_discovery_ladder(claims, run_dir=None):
    """The three rungs, each built from what the wire gave the catalogue."""
    answered = Catalogue()
    answered.note_info(_payload_info(), answered=True)
    claims.is_equal("discovery ladder", "rung 1 is the wildcard request "
                                        "answered",
                    answered.resolve_rung(), 1)
    unsolicited = Catalogue()
    unsolicited.note_info(_payload_info(), answered=False)
    claims.is_equal("discovery ladder", "rung 2 is PAYLOAD_INFO arriving "
                                        "unsolicited",
                    unsolicited.resolve_rung(), 2)
    observed = Catalogue()
    observed.note_state(_payload_state())
    claims.is_equal("discovery ladder", "rung 3 is the rows seen in state "
                                        "reports",
                    observed.resolve_rung(), 3)
    row = observed.rows[(12, 1)]
    claims.holds("discovery ladder", "and rung 3 is labelled observed, not "
                                     "advertised", not row.advertised)


def check_key_map(claims, run_dir=None):
    """The keys, and the legend an operator reads instead of this source."""
    claims.is_equal("key map", "A arms the selected Function", lookup("A"),
                    Action("operation", "ARM"))
    claims.is_equal("key map", "a digit selects and does nothing else",
                    lookup("3"), Action("select", 3))
    claims.is_equal("key map", "the dash space toggles a report kind",
                    lookup("-i"), Action("report-toggle", "PAYLOAD_INFO"))
    claims.is_equal("key map", "a key that is not mapped reads as nothing",
                    lookup("K"), None)
    missing = [key for key in KEYS if key not in legend()]
    claims.is_equal("key map", "the legend covers every key the map holds",
                    missing, [])


def check_clock_math(claims, run_dir=None):
    """The offset math against host times the check states, not measures."""
    slow = estimate_offset(request_usec=1_000, reply_usec=5_000,
                           device_nsec=6_000_000_000)
    claims.is_equal("clock", "the offset from two known host times",
                    slow.offset_usec, 5_997_000.0)
    claims.is_equal("clock", "and the bound half a round trip",
                    slow.bound_usec, 2_000.0)
    quick = estimate_offset(request_usec=10_000, reply_usec=12_000,
                            device_nsec=6_000_900_000)
    best = best_estimate([slow, quick])
    claims.is_equal("clock", "the estimate kept is the lowest round trip",
                    best.rtt_usec, 2_000.0)
    claims.is_equal("clock", "with the spread of the samples beside it",
                    best.spread_usec, 2_000.0)
    claims.is_equal("clock", "and a device timestamp reads back at the "
                             "midpoint of that exchange",
                    best.device_to_host(6_000_900), 11_000.0)


def check_record_format(claims, run_dir=None):
    """The two records, written for real and read back."""
    claims.is_equal("record", "a run directory is stamped at start",
                    stamp_usec(1_767_323_045_000_000), "2026-01-02T03-04-05Z")
    temp = None
    target = run_dir
    if target is None:
        temp = tempfile.TemporaryDirectory()
        target = os.path.join(temp.name, "records")
    try:
        recorder = Recorder(target, clock=lambda: 0)
        frame = bytes(_device_link().heartbeat_encode(0, 8, 0, 0, 4)
                      .pack(_device_link()))
        recorder.event("rx", mav.MAVLink_heartbeat_message(
            type=0, autopilot=8, base_mode=0, custom_mode=0, system_status=4,
            mavlink_version=3), frame)
        recorder.metric({"metric": "census", "kind": "HEARTBEAT", "count": 1})
        recorder.close()
        events = _read_jsonl(os.path.join(target, "events.jsonl"))
        metrics = _read_jsonl(os.path.join(target, "metrics.jsonl"))
    finally:
        if temp is not None:
            temp.cleanup()
    claims.is_equal("record", "the event row holds the raw observation and "
                              "nothing else", sorted(events[0]),
                    sorted(RAW_KEYS))
    claims.is_equal("record", "including the frame bytes as hex",
                    events[0]["hex"], frame.hex())
    claims.is_equal("record", "while the computed number is a metrics row",
                    metrics[0]["count"], 1)


def _read_jsonl(path):
    with open(path) as handle:
        return [json.loads(line) for line in handle]


CHECKS = (check_encode, check_decode, check_discovery_ladder, check_key_map,
          check_clock_math, check_record_format)


def run(out=None, checks=None, run_dir=None):
    """Run every check with no link at all, and hand back the problems - empty
    when the check passed.
    """
    out = out or sys.stdout
    out.write("== client_sim --check: offline encode/decode, no Bench link\n")
    claims = Claims(out)
    problems = []
    for check in (CHECKS if checks is None else checks):
        try:
            check(claims, run_dir)
        except SelfCheckFail as exc:
            problems.append(str(exc))
            out.write("   %-18s FAILED - %s\n" % (exc.area, exc.detail))
    if problems:
        out.write("== self-check FAILED: %d of %d claims failed: %s\n"
                  % (len(problems), claims.count + len(problems),
                     "; ".join(problems)))
        return problems
    out.write("== self-check passed: %d claims, 0 failures\n" % claims.count)
    return problems
