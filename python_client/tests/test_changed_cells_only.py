"""Only the values that changed are rewritten: a status landing rewrites
the last-exchange and log regions and touches nothing above them, and a
frame that changes no panel value leaves the terminal with no rewrite
request at all. The clock is stepped past the coalesce window on purpose -
the draws happen; it is their cell coverage that is under test.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, command_ack,
                      from_device, heartbeat, operation_status, payload_info)


def panel_run(inbound, at, keys):
    """A run on a clock the test walks, with the terminal's event count
    marked after every step so one step's rewrite requests can be read out
    in isolation."""
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    marks = []

    def observe(key, sent, exchanges):
        marks.append(len(terminal.events))

    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(
            link=ScheduledLink(inbound, at, clock), keys=keys, clock=clock,
            out=io.StringIO(), run_dir=run_dir, interface=panels,
            observe=observe)
    return panels, terminal, marks, result


def ack_run():
    """One ACTIVATE that finds the link idle, then its acknowledgement one
    coalesce window later - with a fresh heartbeat in the same batch, so
    the device panel's age text holds still and any rewrite of it would be
    the acknowledgement's doing, not the clock's - then a bare
    acknowledgement to nothing that changes any panel value."""
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None, None,
               from_device(heartbeat()),
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None,
               from_device(heartbeat()),
               from_device(command_ack(mav.MAV_CMD_REQUEST_MESSAGE, 0)),
               None]
    at = [0, 0, 0, 0, 0, 100_000, 100_000, 100_000, 200_000, 200_000,
          200_000]
    return panel_run(inbound, at, ("T", session.WAIT, session.WAIT))


def rows_written_between(terminal, start, end):
    return {event[1] for event in terminal.events[start:end]
            if event[0] == "move"}


class ChangedCellsOnly(unittest.TestCase):
    def setUp(self):
        self.panels, self.terminal, self.marks, _ = ack_run()
        self.exchange_rows = self.panels.region_rows("last exchange")
        self.log_rows = self.panels.region_rows("exchange log")
        self.device_rows = self.panels.region_rows("device panel")
        self.function_rows = self.panels.region_rows("Functions")
        self.after_press, self.after_ack, self.after_idle = self.marks

    def test_the_acknowledgement_draw_happened_at_all(self):
        self.assertEqual(self.panels.render_count, 4)

    def test_an_acknowledgement_rewrites_cells_at_all(self):
        written = rows_written_between(self.terminal, self.after_press,
                                       self.after_ack)
        self.assertTrue(written)

    def test_an_acknowledgement_rewrites_nothing_but_the_exchange_areas(self):
        written = rows_written_between(self.terminal, self.after_press,
                                       self.after_ack)
        allowed = set(range(self.exchange_rows[0], self.exchange_rows[1] + 1))
        allowed |= set(range(self.log_rows[0], self.log_rows[1] + 1))
        self.assertTrue(written <= allowed,
                        "rewrote rows outside the exchange areas: %s"
                        % sorted(written - allowed))

    def test_the_device_panel_and_the_function_table_are_not_rewritten(self):
        written = rows_written_between(self.terminal, self.after_press,
                                       self.after_ack)
        untouched = set(range(self.device_rows[0], self.device_rows[1] + 1))
        untouched |= set(range(self.function_rows[0],
                               self.function_rows[1] + 1))
        self.assertTrue(written.isdisjoint(untouched))

    def test_a_frame_that_changes_no_value_asks_for_no_rewrite(self):
        written = rows_written_between(self.terminal, self.after_ack,
                                       self.after_idle)
        self.assertEqual(written, set())


if __name__ == "__main__":
    unittest.main()
