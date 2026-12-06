"""The exchange log holds commands, acknowledgements, stage changes and
refusals, keeps the flood of periodic state reports out of itself, stays
bounded, and scrolls inside its own region.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, from_device,
                      heartbeat, operation_status, payload_info)

STEP = 100_000


def step_times(inbound, startup=4, step=STEP):
    """Clock values for the link pops: the startup frames at zero, then one
    coalesce window per batch boundary already crossed, so every delivered
    batch is drawn."""
    times = []
    for index, _chunk in enumerate(inbound):
        if index < startup:
            times.append(0)
        else:
            times.append(inbound[startup:index].count(None) * step)
    return times


def log_run(inbound, keys, log_capacity=200):
    """A run on a clock that steps one coalesce window per delivered
    batch, so every step is drawn and the log region can be read back
    from the terminal."""
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock, log_capacity=log_capacity)
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(
            link=ScheduledLink(inbound, step_times(inbound), clock),
            keys=keys, clock=clock,
            out=io.StringIO(), run_dir=run_dir, interface=panels)
    return panels, terminal, result


def log_lines(panels, terminal):
    first, last = panels.region_rows("exchange log")
    return [line.strip() for line in terminal.rows()[first + 1:last + 1]
            if line.strip()]


def discovered(extra_batches=()):
    """Frames up to a discovered single Function, then batches of the
    caller's choosing; each batch arrives one coalesce window after the
    last."""
    return ([from_device(heartbeat()), None,
             from_device(payload_info(payload_id=12, function_id=1,
                                      function_label=b"release")),
             None] + list(extra_batches))


def status(stage, result=None, request_id=1, operation=60):
    return from_device(operation_status(
        stage=stage, result=result, request_id=request_id,
        operation=operation))


class LogHoldsTheExchanges(unittest.TestCase):
    def setUp(self):
        self.panels, self.terminal, _ = log_run(
            discovered([None,
                        status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED), None,
                        status(mav.PAYLOAD_OPERATION_STAGE_EXECUTING),
                        None]),
            ("T", session.WAIT, session.WAIT, session.WAIT))
        self.lines = log_lines(self.panels, self.terminal)

    def test_the_command_is_in_the_log(self):
        self.assertIn("send ACTIVATE payload 12 function 1", self.lines[0])
        self.assertIn("request 1", self.lines[0])

    def test_the_acknowledgement_is_in_the_log(self):
        self.assertTrue(any(line.startswith("acknowledgement ACTIVATE "
                                            "request 1: ACCEPTED")
                            for line in self.lines))

    def test_the_stage_change_is_in_the_log(self):
        self.assertTrue(any(line.startswith("stage report ACTIVATE "
                                            "request 1: EXECUTING")
                            for line in self.lines))

    def test_a_refusal_is_in_the_log_with_its_reason_and_owner(self):
        panels, terminal, _ = log_run(
            discovered([None,
                        status(mav.PAYLOAD_OPERATION_STAGE_REJECTED,
                               mav.PAYLOAD_OPERATION_RESULT_INHIBITED),
                        None]),
            ("T", session.WAIT, session.WAIT))
        lines = log_lines(panels, terminal)
        self.assertTrue(any("refusal owed by the device" in line
                            and "REJECTED INHIBITED" in line
                            for line in lines))


class PeriodicReportsStayOutOfTheLog(unittest.TestCase):
    def test_state_reports_add_no_log_lines(self):
        from wiretest import payload_state
        flood = [from_device(payload_state(12, 1, report_sequence=n))
                 for n in range(1, 4)]
        panels, terminal, _ = log_run(
            discovered([None,
                        status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED), None]
                       + flood + [None]),
            ("T", session.WAIT, session.WAIT, session.WAIT))
        lines = log_lines(panels, terminal)
        self.assertEqual(len(lines), 2)
        self.assertTrue(all("PAYLOAD_STATE" not in line for line in lines))


class LogIsBounded(unittest.TestCase):
    def setUp(self):
        self.panels, self.terminal, _ = log_run(
            discovered([None,
                        status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED), None,
                        None,
                        status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED,
                               request_id=2), None,
                        status(mav.PAYLOAD_OPERATION_STAGE_EXECUTING,
                               request_id=2), None]),
            ("T", session.WAIT, "T", session.WAIT, session.WAIT),
            log_capacity=4)
        self.lines = log_lines(self.panels, self.terminal)

    def test_the_log_never_grows_past_its_capacity(self):
        self.assertEqual(len(self.lines), 4)

    def test_the_oldest_line_makes_way_for_the_newest(self):
        self.assertIn("request 2: EXECUTING", self.lines[-1])
        self.assertFalse(any("request 1" in line and
                             line.startswith("send")
                             for line in self.lines))


if __name__ == "__main__":
    unittest.main()
