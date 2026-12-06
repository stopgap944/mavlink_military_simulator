"""The three states a Function row reads, so quiet is never mistaken for
unchanged: it never reported, it is current, and it has gone stale. The
stale mark comes from the report's own validity period when it carries one,
and from twice the installed interval when it does not - which is the only
reading available for PAYLOAD_INFO, a report that carries no validity period
at all. The clock is injected, so the ages and both limits are asserted
against known values.
"""
import io
import tempfile
import unittest

from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, from_device,
                      heartbeat, payload_info, payload_state)

STEP = 100_000

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]


def staleness_run(inbound, at, keys):
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, at, clock), keys=keys,
                    clock=clock, out=io.StringIO(), run_dir=run_dir,
                    interface=panels)
    return panels, terminal.text()


def one_state(valid_for_msec=1000):
    return [None, from_device(payload_state(12, 1,
                                            valid_for_msec=valid_for_msec)),
            None]


def function_row(text):
    for line in text.splitlines():
        if line.startswith(">1 payload 12 function 1"):
            return line.strip()
    return None


class NeverReported(unittest.TestCase):
    def setUp(self):
        _, text = staleness_run(list(STARTUP), [0] * 4, (session.WAIT,))
        self.row = function_row(text)

    def test_a_function_that_never_reported_says_so(self):
        self.assertIn("never reported", self.row)

    def test_never_reported_is_not_the_same_as_a_current_row(self):
        _, current = staleness_run(list(STARTUP) + one_state(),
                                   [0, 0, 0, 0, 0, 0, STEP],
                                   (session.WAIT, session.WAIT))
        self.assertNotEqual(self.row, function_row(current))


class Current(unittest.TestCase):
    def setUp(self):
        _, self.text = staleness_run(list(STARTUP) + one_state(),
                                     [0, 0, 0, 0, 0, 0, 400_000],
                                     (session.WAIT, session.WAIT))
        self.row = function_row(self.text)

    def test_a_report_inside_its_own_validity_period_reads_current(self):
        self.assertIn("state 0.4 s ago", self.row)

    def test_a_current_row_carries_no_stale_mark(self):
        self.assertNotIn("STALE", self.row)


class StaleByTheReportsOwnValidity(unittest.TestCase):
    def setUp(self):
        _, self.text = staleness_run(list(STARTUP) + one_state(),
                                     [0, 0, 0, 0, 0, 0, 3_200_000],
                                     (session.WAIT, session.WAIT))
        self.row = function_row(self.text)

    def test_a_report_past_its_validity_period_is_marked_stale(self):
        self.assertIn("STALE 3.2 s ago past 1 s validity", self.row)

    def test_a_stale_row_still_says_when_the_state_arrived(self):
        self.assertIn("STALE", self.row)
        self.assertIn("3.2 s ago", self.row)

    def test_stale_does_not_read_as_never_reported(self):
        _, never = staleness_run(list(STARTUP), [0] * 4, (session.WAIT,))
        self.assertNotIn("never reported", self.row)
        self.assertIn("never reported", function_row(never))


class StaleByTwiceTheInstalledInterval(unittest.TestCase):
    def setUp(self):
        # A state report carrying no validity period at all, under a 50 hertz
        # Stream rule: the limit is twice the installed interval, 0.04 s.
        _, self.text = staleness_run(
            list(STARTUP) + one_state(valid_for_msec=0),
            [0, 0, 0, 0, 0, 0, 400_000], ("r", session.WAIT))
        self.row = function_row(self.text)

    def test_no_validity_period_falls_back_to_the_installed_rule(self):
        self.assertIn("STALE 0.4 s ago past 0.04 s 2x rule", self.row)

    def test_the_two_limits_are_told_apart(self):
        _, by_validity = staleness_run(list(STARTUP) + one_state(),
                                       [0, 0, 0, 0, 0, 0, 3_200_000],
                                       (session.WAIT, session.WAIT))
        self.assertIn("validity", function_row(by_validity))
        self.assertIn("2x rule", self.row)


class AReportKindWithNoValidityPeriodAtAll(unittest.TestCase):
    """PAYLOAD_INFO never carries a validity period, so its panel can only
    read the installed interval - a staleness rule built on validity alone
    would break on it."""

    def setUp(self):
        _, self.text = staleness_run(
            list(STARTUP) + [None, None],
            [0, 0, 0, 0, 0, 1_200_000], ("-i", session.WAIT))

    def test_the_info_panel_marks_the_row_stale_past_the_installed_limit(self):
        self.assertIn("payload 12 function 1  STALE 1.2 s ago "
                      "past 0.2 s 2x rule", self.text)

    def test_a_recent_info_report_is_not_marked_stale(self):
        _, text = staleness_run(list(STARTUP) + [None, None],
                                [0, 0, 0, 0, 0, STEP], ("-i", session.WAIT))
        self.assertIn("payload 12 function 1  0.1 s ago", text)
        self.assertNotIn("STALE", text)


if __name__ == "__main__":
    unittest.main()
