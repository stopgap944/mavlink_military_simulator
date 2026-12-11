"""The unattended startup run: nobody is watching, so the run asserts what it
saw instead of printing it for an operator. The clock exchange is what the
startup chain cannot be silent about - an answer that echoes no marker this
Client asked, or that names some other requester, ends the run non-zero.
"""
import io
import tempfile
import unittest

from bench_client import modes
from bench_client.clock import SteppedClock
from bench_client.transport import FakeLink
from wiretest import (DEV_COMP, DEV_SYS, from_device, heartbeat, payload_info,
                      timesync_reply)


def clocked_inbound(replies, target, source=None):
    """A board that greets, advertises one Function, then answers the clock
    burst; source overrides the sys/comp that sends the answers.
    """
    sender = source or (DEV_SYS, DEV_COMP)
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")), None]
    for marker, device_usec in replies:
        inbound.append(from_device(timesync_reply(marker, device_usec,
                                                 target=target),
                                   sys_id=sender[0], comp_id=sender[1]))
    return inbound


def startup_run(replies=((1, 6_000_000), (2, 6_001_000)), target=None,
                source=None, inbound=None):
    """replies are the marker each answer echoes - a burst marker this Client
    really asked for, or some other number - and the device clock it carries.
    """
    frames = (clocked_inbound(replies, target, source) if inbound is None
              else inbound)
    with tempfile.TemporaryDirectory() as run_dir:
        out = io.StringIO()
        clock = SteppedClock(start=0, step=0)
        result = modes.startup(FakeLink(frames), out, clock=clock,
                               run_dir=run_dir)
    return result, out.getvalue()


class AStartupRunThatHolds(unittest.TestCase):
    def setUp(self):
        self.result, self.out = startup_run()

    def test_the_run_exits_zero(self):
        self.assertEqual(self.result.exit_status, 0)

    def test_the_clock_echo_assertion_is_reported_as_held(self):
        self.assertIn("startup assertion clock-echo: held", self.out)

    def test_the_requester_assertion_is_reported_as_held(self):
        self.assertIn("startup assertion clock-target: held", self.out)

    def test_the_source_assertion_is_reported_as_held(self):
        self.assertIn("startup assertion clock-source: held", self.out)

    def test_the_run_says_it_completed(self):
        self.assertIn("== startup complete", self.out)

    def test_the_exit_report_still_closes_the_run(self):
        self.assertIn("message kinds seen (count):", self.out)


class AStartupRunThatDoesNotHold(unittest.TestCase):
    def test_a_reply_that_echoes_nothing_asked_fails_the_clock_echo(self):
        result, out = startup_run(replies=((99, 6_000_000),))
        self.assertNotEqual(result.exit_status, 0)
        self.assertIn("startup assertion clock-echo: FAILED", out)
        self.assertIn("ts1 99", out)

    def test_a_reply_aimed_at_another_requester_fails_the_target_reading(self):
        result, out = startup_run(replies=((1, 6_000_000),), target=(9, 9))
        self.assertNotEqual(result.exit_status, 0)
        self.assertIn("startup assertion clock-target: FAILED", out)
        self.assertIn("sys 9 comp 9", out)

    def test_a_reply_from_another_component_fails_the_clock_echo(self):
        # A foreign component answering the probe from its own clock carries
        # the same mirrored ts1; its estimate is not the device's (#125).
        result, out = startup_run(replies=((1, 6_000_000),), source=(3, 17))
        self.assertNotEqual(result.exit_status, 0)
        self.assertIn("startup assertion clock-echo: FAILED", out)
        self.assertIn("startup assertion clock-source: FAILED", out)
        self.assertIn("sys 3 comp 17", out)

    def test_a_reply_that_asks_instead_of_answering_fails_the_clock_echo(self):
        result, out = startup_run(replies=((0, 6_000_000),))
        self.assertNotEqual(result.exit_status, 0)
        self.assertIn("startup assertion clock-echo: FAILED", out)

    def test_a_failure_is_named_the_way_the_startup_chain_names_it(self):
        _result, out = startup_run(replies=((99, 6_000_000),))
        self.assertIn("== startup FAILED:", out)

    def test_a_silent_link_ends_the_run_non_zero(self):
        result, out = startup_run(inbound=[])
        self.assertNotEqual(result.exit_status, 0)
        self.assertIn("startup assertion link: FAILED", out)

    def test_a_board_that_never_answers_the_clock_fails_the_echo(self):
        result, out = startup_run(replies=())
        self.assertNotEqual(result.exit_status, 0)
        self.assertIn("no TIMESYNC answer came back", out)


if __name__ == "__main__":
    unittest.main()
