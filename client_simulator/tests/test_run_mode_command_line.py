"""The command line: the four ways to run the one tool, and the name the
unattended startup run has always answered to. A bare invocation - no mode
flag - is still the startup chain, because the evidence written against that
command has to keep running.
"""
import io
import os
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import client_sim
from bench_client.transport import FakeLink
from wiretest import (from_device, heartbeat, operation_status, payload_info,
                      timesync_reply)


class HeldOpen(Exception):
    """Raised by an opener the offline check is not supposed to reach."""


def exploding_opener(port, baud):
    raise HeldOpen("the offline self-check opened the Bench link")


def main_run(argv, inbound=(), **kwargs):
    # The suite is not a bench run: hand the recorder a directory so its
    # default never stamps the tracked evidence tree (issue #46).
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        status = client_sim.main(argv + ["--run-dir", run_dir], out=out,
                                 link=FakeLink(list(inbound)), **kwargs)
    return status, out.getvalue()


def discovery_inbound():
    return [from_device(heartbeat()), None,
            from_device(payload_info(payload_id=12, function_id=1,
                                     function_label=b"release")), None]


def startup_inbound():
    """A board that greets, advertises one Function, and answers the first two
    requests of the clock burst."""
    return discovery_inbound() + [
        from_device(timesync_reply(1, 6_000_000)),
        from_device(timesync_reply(2, 6_000_000))]


def script_file(text):
    handle = tempfile.NamedTemporaryFile("w", suffix=".script", delete=False)
    handle.write(text)
    handle.close()
    return handle.name


class TheUnattendedStartupRun(unittest.TestCase):
    """The name the evidence was written against: a bare invocation."""

    def test_a_bare_invocation_runs_the_startup_chain(self):
        status, out = main_run([], startup_inbound())
        self.assertEqual(status, 0)
        self.assertIn("== startup complete", out)

    def test_the_startup_mode_also_answers_to_a_named_flag(self):
        status, out = main_run(["--startup"], startup_inbound())
        self.assertEqual(status, 0)
        self.assertIn("startup assertion clock-echo: held", out)

    def test_a_bare_invocation_with_nothing_answered_exits_non_zero(self):
        status, out = main_run([], [])
        self.assertNotEqual(status, 0)
        self.assertIn("== startup FAILED:", out)


class TheScriptedRun(unittest.TestCase):
    def setUp(self):
        self.path = script_file(
            "# arm, watch it run, quit\n"
            "T expect sent=ACTIVATE ack=ACCEPTED\n")
        self.inbound = discovery_inbound() + [
            from_device(operation_status(
                stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED,
                operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None]

    def tearDown(self):
        os.unlink(self.path)

    def test_a_key_script_with_expectations_runs_and_holds(self):
        status, out = main_run(["--script", self.path], self.inbound,
                               session_id=1)
        self.assertEqual(status, 0)
        self.assertIn("run summary:", out)

    def test_a_scripted_run_that_does_not_hold_exits_non_zero(self):
        status, out = main_run(["--script", script_file(
            "T expect ack=REJECTED\n")], self.inbound)
        self.assertNotEqual(status, 0)
        self.assertIn("step 1 unmet", out)

    def test_a_scripted_run_to_a_pipe_prints_the_exit_report_alone(self):
        _status, out = main_run(["--script", self.path], self.inbound,
                                is_terminal=False)
        self.assertNotIn("key legend", out)

    def test_a_scripted_run_to_a_terminal_draws_the_interface(self):
        _status, out = main_run(["--script", self.path], self.inbound,
                                is_terminal=True)
        self.assertIn("\x1b[", out)

    def test_a_key_script_that_cannot_be_read_says_so(self):
        status, out = main_run(["--script", "/no/such/script"],
                               self.inbound)
        self.assertNotEqual(status, 0)
        self.assertIn("cannot read key script", out)


class TheInteractiveRun(unittest.TestCase):
    def test_the_interactive_flag_draws_the_interface(self):
        status, out = main_run(["--interactive"], discovery_inbound(),
                               keys=["q"])
        self.assertEqual(status, 0)
        self.assertIn("\x1b[", out)
        self.assertIn("-- device panel", out)

    def test_the_interactive_run_still_prints_the_exit_report(self):
        _status, out = main_run(["--interactive"], discovery_inbound(),
                                keys=["q"])
        self.assertIn("run summary:", out)


class TheOfflineSelfCheck(unittest.TestCase):
    def test_check_passes_with_no_board_attached(self):
        out = io.StringIO()
        # The opener raises if the entry point reaches for a Bench link at all.
        status = client_sim.main(["--check"], out=out, opener=exploding_opener)
        self.assertEqual(status, 0)
        self.assertIn("== self-check passed", out.getvalue())


if __name__ == "__main__":
    unittest.main()
