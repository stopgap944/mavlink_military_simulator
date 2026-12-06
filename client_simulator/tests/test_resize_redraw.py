"""A terminal resize means one re-layout and one full redraw: the screen
comes back whole at the new size with no garbled panels - old wide rows
left over, titles half-drawn - and the changed-cell rewriting keeps
working at the new size afterwards.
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
NEW_WIDTH, NEW_HEIGHT = 60, 14


def step_times(inbound, startup=4, step=STEP):
    times = []
    for index, _chunk in enumerate(inbound):
        if index < startup:
            times.append(0)
        else:
            times.append(inbound[startup:index].count(None) * step)
    return times


def resize_run():
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None, None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_EXECUTING,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None]
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock, width=80, height=24)
    marks = []

    def observe(key, sent, exchanges):
        marks.append(len(terminal.events))
        if key == "T":
            panels.resize(NEW_WIDTH, NEW_HEIGHT)

    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, step_times(inbound), clock),
                    keys=("T", session.WAIT, session.WAIT), clock=clock,
                    out=io.StringIO(), run_dir=run_dir, interface=panels,
                    observe=observe)
    return panels, terminal, marks


class ResizeRedraw(unittest.TestCase):
    def setUp(self):
        self.panels, self.terminal, self.marks = resize_run()
        self.after_press, self.after_resize, self.after_next = self.marks

    def test_the_resize_triggers_exactly_one_full_redraw(self):
        clears = [event for event
                  in self.terminal.events[self.after_press:self.after_resize]
                  if event[0] == "clear"]
        self.assertEqual(len(clears), 1)
        self.assertEqual(self.panels.render_count, 4)

    def test_every_region_comes_back_whole_at_the_new_size(self):
        rows = self.terminal.text_at(self.after_resize).splitlines()
        titles = [line for line in rows if line.startswith("-- ")]
        self.assertEqual([line[3:].split(" ")[0] for line in titles[:5]],
                         ["device", "Functions", "last", "stream",
                          "exchange"])

    def test_no_wide_rows_are_left_over_from_the_old_layout(self):
        for line in self.terminal.rows():
            self.assertLessEqual(len(line.rstrip()), NEW_WIDTH)

    def test_changed_cell_rewriting_still_holds_after_the_resize(self):
        exchange = self.panels.region_rows("last exchange")
        log = self.panels.region_rows("exchange log")
        device = self.panels.region_rows("device panel")
        # The device panel's age line rewrites on its own as the clock
        # moves; everything else must stay inside the areas that changed.
        allowed = set(range(exchange[0], exchange[1] + 1))
        allowed |= set(range(log[0], log[1] + 1))
        allowed |= set(range(device[0], device[1] + 1))
        written = {event[1] for event
                   in self.terminal.events[self.after_resize:self.after_next]
                   if event[0] == "move"}
        self.assertTrue(written)
        self.assertTrue(written <= allowed)
        self.assertTrue(set(range(exchange[0] + 1, exchange[1] + 1))
                        & written)


if __name__ == "__main__":
    unittest.main()
