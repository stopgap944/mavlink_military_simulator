"""Per-exchange timing: what an acknowledgement costs on this link, kept
apart from what the device's 100 ms tick costs.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from wiretest import (ScheduledLink, from_device, heartbeat, operation_status,
                      payload_info, unlabelled_ms_readings)

# The command goes out at one second past, on the host clock.
COMMAND_USEC = 1_000_000
ACK_USEC = COMMAND_USEC + 2_000
EXECUTING_USEC = COMMAND_USEC + 102_000
COMPLETED_USEC = COMMAND_USEC + 202_000


def exchange_run(keys=("T", session.WAIT, session.WAIT)):
    """One ACTIVATE, acknowledged two milliseconds later, then two stage
    reports a hundred milliseconds apart, all at times the test set."""
    inbound = [
        from_device(heartbeat()), None,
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
            operation=mav.PAYLOAD_OPERATION_ACTIVATE)),
    ]
    at = [0, 0, 0, COMMAND_USEC, ACK_USEC, ACK_USEC, EXECUTING_USEC,
          EXECUTING_USEC, COMPLETED_USEC]
    clock = SteppedClock(start=0, step=0)
    link = ScheduledLink(inbound, at, clock)
    out = io.StringIO()
    # the prefix pins an "ms" into the printed records path (#104)
    with tempfile.TemporaryDirectory(prefix="ms") as run_dir:
        result = session.run(link=link, keys=keys, clock=clock, out=out,
                             run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return result, out.getvalue(), metrics


def exchange_rows(metrics):
    return [row for row in metrics if row.get("metric") == "exchange"]


class AcknowledgementGroup(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = exchange_run()
        self.row = exchange_rows(self.metrics)[0]

    def test_the_command_to_acknowledgement_time_is_the_gap_it_was_set(self):
        self.assertEqual(self.row["command_to_ack_host_usec"], 2000)

    def test_the_acknowledgement_is_the_first_status_and_no_more(self):
        self.assertEqual(self.row["ack_stage"], "ACCEPTED")
        self.assertEqual([r["stage"] for r in self.row["stage_reports"]],
                         ["EXECUTING", "COMPLETED"])

    def test_the_acknowledgement_time_is_labelled_host_side(self):
        self.assertEqual(self.row["clock"], "host-side")
        self.assertIn("command to acknowledgement 2.0 ms host-side", self.out)


class StageGroup(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = exchange_run()
        self.row = exchange_rows(self.metrics)[0]

    def test_the_command_to_first_stage_report_time_is_the_gap_it_was_set(
            self):
        self.assertEqual(self.row["command_to_first_stage_report_host_usec"],
                         102_000)

    def test_the_stage_to_stage_deltas_are_the_gaps_they_were_set(self):
        self.assertEqual(self.row["stage_deltas_host_usec"], [100_000])

    def test_a_stage_delta_is_not_read_as_link_latency(self):
        self.assertNotEqual(self.row["stage_deltas_host_usec"],
                            [self.row["command_to_ack_host_usec"]])

    def test_the_stage_times_are_printed_labelled_host_side(self):
        self.assertIn("command to first stage report 102.0 ms host-side",
                      self.out)
        self.assertIn("stage to stage 100.0 ms host-side", self.out)

    def test_every_printed_number_is_labelled_host_side(self):
        self.assertEqual(unlabelled_ms_readings(self.out), [])


def unanswered_run():
    """One ACTIVATE the device never answers."""
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(function_label=b"release")), None]
    clock = SteppedClock(start=COMMAND_USEC, step=0)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, clock=clock), keys=("T",),
                    clock=clock, out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return out.getvalue(), metrics


class UnansweredExchange(unittest.TestCase):
    def setUp(self):
        self.out, self.metrics = unanswered_run()

    def test_a_request_that_was_never_answered_has_no_acknowledgement(self):
        row = exchange_rows(self.metrics)[0]
        self.assertIsNone(row["command_to_ack_host_usec"])
        self.assertIsNone(row["command_to_first_stage_report_host_usec"])

    def test_a_request_that_was_never_answered_says_so_on_screen(self):
        self.assertIn("no report yet", self.out)


class OneRowPerExchange(unittest.TestCase):
    def test_two_presses_record_two_exchanges_with_their_own_request_ids(self):
        _, _, metrics = exchange_run(keys=("T", session.WAIT, "T"))
        rows = exchange_rows(metrics)
        self.assertEqual([row["request_id"] for row in rows], [1, 2])
        self.assertEqual([row["operation"] for row in rows],
                         ["ACTIVATE", "ACTIVATE"])


if __name__ == "__main__":
    unittest.main()
