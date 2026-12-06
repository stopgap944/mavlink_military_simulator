"""Scripted mode's output follows what it is being written to: a terminal gets
the interface drawn on it beside the running commentary, a pipe gets the exit
report - census, run summary, where the records are - and nothing else, so a
scripted run in a test log or a CI job stays readable.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import modes
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from bench_client.transport import FakeLink
from wiretest import (RecordingTerminal, from_device, heartbeat,
                      operation_status, payload_info)

REGIONS = ("-- device panel", "-- Functions", "-- last exchange",
           "-- stream rates", "-- exchange log")

SCRIPT = ["T expect sent=ACTIVATE", "wait expect stage=EXECUTING", "q"]


def status(stage, result=None):
    return [from_device(operation_status(
        stage=stage, result=mav.PAYLOAD_OPERATION_RESULT_UNKNOWN
        if result is None else result,
        operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None]


def scripted_run(is_terminal, lines=SCRIPT):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None] + status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED) \
        + status(mav.PAYLOAD_OPERATION_STAGE_EXECUTING)
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    with tempfile.TemporaryDirectory() as run_dir:
        out = io.StringIO()
        result = modes.scripted(
            FakeLink(inbound), lines, out, is_terminal, clock=clock,
            run_dir=run_dir,
            interface=Panels(terminal, clock=clock, width=60, height=24))
    return result, out.getvalue(), terminal


class OutputIsATerminal(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.terminal = scripted_run(True)

    def test_the_interface_is_drawn(self):
        text = self.terminal.text()
        for title in REGIONS:
            self.assertIn(title, text)

    def test_the_running_commentary_is_printed_as_well(self):
        self.assertIn("send ACTIVATE", self.out)
        self.assertIn("key legend", self.out)

    def test_the_exit_report_closes_the_run(self):
        self.assertIn("run summary:", self.out)


class OutputIsNotATerminal(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.terminal = scripted_run(False)

    def test_the_exit_report_is_printed(self):
        self.assertIn("message kinds seen (count):", self.out)
        self.assertIn("run summary:", self.out)
        self.assertIn("records:", self.out)

    def test_the_summary_prints_alone(self):
        for line in ("key legend", "discovery rung", "send ACTIVATE",
                     "acknowledgement", "clock: sending"):
            self.assertNotIn(line, self.out)

    def test_nothing_is_asked_of_the_terminal(self):
        self.assertEqual(self.terminal.events, [])

    def test_an_unmet_expectation_is_still_printed(self):
        _, out, _ = scripted_run(False, ["T expect ack=REJECTED"])
        self.assertIn("step 1 unmet", out)

    def test_the_run_holds_the_status_the_script_asked_for(self):
        self.assertEqual(self.result.exit_status, 0)


if __name__ == "__main__":
    unittest.main()
