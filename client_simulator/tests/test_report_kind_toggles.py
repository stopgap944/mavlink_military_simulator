"""Each report kind has its own toggle: one dash key installs that kind's own
Stream rule and adds its own region, the next press of the same key removes
the rule with interval -1 and takes the region away, and the region appears
without moving what the operator was already reading. The clock is stepped
one coalesce window per delivered batch and a fresh heartbeat rides each
batch, so the device panel's age text holds still and any rewrite of it
would be the toggle's doing.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from bench_client.transport import FakeLink
from wiretest import (LogTerminal, LoggedLink, RecordingTerminal,
                      ScheduledLink, decode, from_device, heartbeat,
                      payload_info, payload_measurement, printed_before)

STEP = 100_000
TOGGLED = (("-i", mav.MAVLINK_MSG_ID_PAYLOAD_INFO),
           ("-r", mav.MAVLINK_MSG_ID_PAYLOAD_RESOURCE),
           ("-n", mav.MAVLINK_MSG_ID_PAYLOAD_INHIBIT),
           ("-m", mav.MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT))

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]


def wire_run(keys):
    link = FakeLink(list(STARTUP))
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    return result, out.getvalue()


def logged_run(keys):
    log = []
    terminal = LogTerminal(log)
    link = LoggedLink(log, list(STARTUP))
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=terminal, run_dir=run_dir)
    return result, log, terminal.printed()


def panel_run(keys, extra_batches=(), extra_times=()):
    inbound = list(STARTUP) + list(extra_batches)
    at = [0] * len(STARTUP) + list(extra_times)
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    marks = []

    def observe(key, sent, exchanges):
        marks.append(len(terminal.events))

    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=ScheduledLink(inbound, at, clock),
                             keys=keys, clock=clock, out=io.StringIO(),
                             run_dir=run_dir, interface=panels,
                             observe=observe)
    return panels, terminal, marks, result


def rule_frames(sent):
    return [msg for msg in decode(sent)
            if msg.get_type() == "COMMAND_LONG"
            and msg.command == mav.MAV_CMD_SET_MESSAGE_INTERVAL]


def rows_written_between(terminal, start, end):
    return {event[1] for event in terminal.events[start:end]
            if event[0] == "move"}


class ToggleInstallsItsOwnRule(unittest.TestCase):
    def setUp(self):
        self.result, self.out = wire_run(tuple(key for key, _ in TOGGLED))
        self.commands = rule_frames(self.result.sent)

    def test_each_toggle_installs_its_kinds_own_rule(self):
        self.assertEqual([(int(cmd.param1), int(cmd.param2))
                          for cmd in self.commands],
                         [(msg_id, 1_000_000) for _key, msg_id in TOGGLED]
                         + [(msg_id, -1) for _key, msg_id in TOGGLED])

    def test_the_toggle_rung_fits_the_leanest_row_budget(self):
        # The guard bounds the rung by the cheapest worst case: a
        # function-keyed wildcard is charged the inventory of four
        # Functions (ICD §3), four frames a second at this rung - inside
        # the dropper row's 6 fps periodic budget, which the old
        # device-tick rung's forty was not. A record-level wildcard pads
        # both dimensions and charges sixteen; the lean row refusing
        # that is "Stream Limits", not a rung too fast to hold.
        for cmd in self.commands:
            if int(cmd.param2) > 0:
                self.assertLessEqual(4 * 1e6 / int(cmd.param2), 6,
                                     "a wildcard at %d us charges over the "
                                     "dropper row's 6 fps" % int(cmd.param2))

    def test_a_toggle_rule_is_a_wildcard_with_zero_spares(self):
        for cmd in self.commands:
            for name in ("param3", "param4", "param5", "param6", "param7"):
                self.assertEqual(getattr(cmd, name), 0.0,
                                 "%s is not the zero wildcard" % name)

    def test_the_toggle_names_the_kind_before_the_command_goes_out(self):
        _, log, _ = logged_run(("-m",))
        before = printed_before(log, "COMMAND_LONG", 4)
        self.assertIn("PAYLOAD_MEASUREMENT", before)
        self.assertIn("1000000", before)


class ToggleRemovesItsOwnRule(unittest.TestCase):
    def test_the_second_press_removes_the_rule_at_interval_minus_one(self):
        result, _ = wire_run(("-m", "-m"))
        self.assertEqual([(int(cmd.param1), int(cmd.param2))
                          for cmd in rule_frames(result.sent)],
                         [(mav.MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 1_000_000),
                          (mav.MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, -1)])

    def test_the_removal_names_the_kind_before_the_command_goes_out(self):
        _, log, _ = logged_run(("-m", "-m"))
        before = printed_before(log, "COMMAND_LONG", 5)
        self.assertIn("remove", before.lower())
        self.assertIn("PAYLOAD_MEASUREMENT", before)


class ToggleAddsAndRemovesARegion(unittest.TestCase):
    def setUp(self):
        self.panels, self.terminal, self.marks, _ = panel_run(
            ("p", "-m", session.WAIT),
            extra_batches=[None, None,
                           from_device(heartbeat()),
                           from_device(payload_measurement(12, 1)), None],
            extra_times=[0, 0, STEP, STEP, STEP])
        self.after_press = self.terminal.text_at(self.marks[1])
        self.after_report = self.terminal.text()

    def test_the_toggle_adds_a_region_of_its_own(self):
        self.assertIn("-- measurement", self.after_press)

    def test_the_new_region_waits_for_its_reports(self):
        self.assertIn("awaiting PAYLOAD_MEASUREMENT", self.after_press)

    def test_the_region_names_the_report_that_arrived(self):
        self.assertIn("payload 12 function 1", self._region_text(
            self.panels, self.terminal, "measurement"))

    def test_the_second_press_takes_the_region_with_it(self):
        panels, terminal, _, _ = panel_run(("-m", "-m"))
        self.assertNotIn("-- measurement", terminal.text())
        self.assertIsNone(panels.region_rows("measurement"))

    def _region_text(self, panels, terminal, title):
        first, last = panels.region_rows(title)
        return "\n".join(terminal.rows()[first + 1:last + 1])


class ARegionAppearsWithoutMovingTheRest(unittest.TestCase):
    def setUp(self):
        self.baseline, self.baseline_terminal, self.baseline_marks, _ = \
            panel_run(("p",))
        self.panels, self.terminal, self.marks, _ = panel_run(("p", "-m"))
        self.press_start, self.press_end = self.marks

    def test_the_regions_above_the_new_one_hold_their_rows(self):
        for title in ("device panel", "Functions", "last exchange",
                      "stream rates"):
            self.assertEqual(self.baseline.region_rows(title)[0],
                             self.panels.region_rows(title)[0],
                             "%s moved when the region appeared" % title)

    def test_the_exchange_log_shrinks_from_the_top_only(self):
        base_first, base_last = self.baseline.region_rows("exchange log")
        first, last = self.panels.region_rows("exchange log")
        self.assertEqual(last, base_last)
        # The new region's title and its one waiting row, plus the tick note
        # the rates region only carries once a rule is on it.
        self.assertEqual(first - base_first, 3)

    def test_the_press_rewrites_nothing_above_the_rates(self):
        written = rows_written_between(self.terminal, self.press_start,
                                       self.press_end)
        allowed = set(range(self.panels.region_rows("stream rates")[0],
                            self.panels.region_rows("exchange log")[1] + 1))
        self.assertTrue(written <= allowed,
                        "rewrote rows above the rates: %s"
                        % sorted(written - allowed))

    def test_the_press_rewrites_the_device_panel_and_the_table_no_rows(self):
        written = rows_written_between(self.terminal, self.press_start,
                                       self.press_end)
        untouched = set()
        for title in ("device panel", "Functions", "last exchange"):
            first, last = self.panels.region_rows(title)
            untouched |= set(range(first, last + 1))
        self.assertTrue(written.isdisjoint(untouched))


if __name__ == "__main__":
    unittest.main()
