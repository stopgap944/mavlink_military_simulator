"""The split between the two records: events.jsonl holds raw observations
only and metrics.jsonl holds the computed numbers, so changing a latency
definition is a new reading of an old capture, not an invalidated one.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import (from_device, heartbeat, operation_status, payload_info,
                      unknown_frame)

# The raw observation set the spec fixes: stamp, direction, kind, decoded
# fields, the key press that caused it, and the frame bytes.
RAW_KEYS = {"seq", "t_usec", "dir", "msg", "key", "fields", "hex"}

COMPUTED = ("command_to_ack", "stage_deltas", "jitter", "offset_usec",
            "delivered_hz", "bound_usec")


def driven_run():
    """One completed operation: an acknowledgement and two stage reports, so
    the run has a latency to compute and a number to leak."""
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")), None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_EXECUTING,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_COMPLETED,
                   result=mav.PAYLOAD_OPERATION_RESULT_SUCCESS,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None]
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=FakeLink(inbound), keys=("T", session.WAIT,
                                                  session.WAIT,
                                                  session.WAIT),
                    clock=lambda: 0, out=io.StringIO(), run_dir=run_dir)
        with open(os.path.join(run_dir, "events.jsonl")) as fh:
            events = [json.loads(line) for line in fh]
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return events, metrics


class RawRecordHoldsOnlyObservations(unittest.TestCase):
    def setUp(self):
        self.events, self.metrics = driven_run()

    def test_an_event_row_carries_the_observation_and_nothing_else(self):
        for row in self.events:
            self.assertEqual(set(row), RAW_KEYS)

    def test_no_computed_number_leaked_into_the_raw_record(self):
        for row in self.events:
            for name in COMPUTED:
                self.assertNotIn(name, row)

    def test_the_computed_latency_rides_in_the_metrics(self):
        exchanges = [row for row in self.metrics
                     if row.get("metric") == "exchange"]
        self.assertEqual(len(exchanges), 1)
        self.assertIsNotNone(exchanges[0]["command_to_ack_host_usec"])
        self.assertEqual(exchanges[0]["stage_deltas_host_usec"], [0])


class RawRecordKeepsTheFrameBytes(unittest.TestCase):
    def setUp(self):
        self.frame = unknown_frame(3)
        with tempfile.TemporaryDirectory() as run_dir:
            session.run(link=FakeLink([from_device(heartbeat()),
                                       self.frame]),
                        keys=(), clock=lambda: 0, out=io.StringIO(),
                        run_dir=run_dir)
            with open(os.path.join(run_dir, "events.jsonl")) as fh:
                self.events = [json.loads(line) for line in fh]

    def test_a_frame_this_build_cannot_read_is_recorded_by_its_hex(self):
        rows = [row for row in self.events
                if row["hex"] == self.frame.hex()]
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["msg"], "UNKNOWN_3")


if __name__ == "__main__":
    unittest.main()
