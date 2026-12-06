"""An interactive run notices a terminal resize by itself: the draw after a
size change is one re-layout and one full redraw at the new size, without
anyone calling into the interface.

The check is a per-loop size read - the mode reads the terminal size
before each key is handled, so the key reader's own short timeout bounds
how long a resize takes to show up - rather than a signal handler, so
nothing reaches into the run from outside it. A test brings its own size
reader and its own keys, and the run never touches a terminal."""
import io
import tempfile
import unittest

from bench_client import modes
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from bench_client.transport import FakeLink
from wiretest import (RecordingTerminal, from_device, heartbeat, payload_info)

REGIONS = ("-- device panel", "-- Functions", "-- last exchange",
           "-- stream rates")


class SizeScript:
    """The sizes the terminal reports, one per read, holding the last."""

    def __init__(self, sizes):
        self.sizes = list(sizes)
        self.index = 0

    def __call__(self):
        size = self.sizes[min(self.index, len(self.sizes) - 1)]
        self.index += 1
        return size


def watched_run(sizes, keys=("1", "T", "q"), width=80, height=24):
    script = SizeScript(sizes)
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None]
    with tempfile.TemporaryDirectory() as run_dir:
        modes.interactive(FakeLink(inbound), io.StringIO(), keys=keys,
                          clock=clock, run_dir=run_dir,
                          interface=Panels(terminal, clock=clock,
                                           width=width, height=height),
                          size_reader=script)
    return terminal


class AResizeMidway(unittest.TestCase):
    def setUp(self):
        # 80x24 for the opening draw, then the window is dragged to 60x14
        # before the next key arrives; the step that handles that key is
        # the one re-layout and full redraw.
        self.terminal = watched_run([(80, 24), (80, 24), (60, 14), (60, 14)])
        self.text = self.terminal.text()

    def test_one_full_redraw_follows_the_resize(self):
        clears = [event for event in self.terminal.events
                  if event[0] == "clear"]
        self.assertEqual(len(clears), 2)  # the opening draw, the resize

    def test_the_screen_comes_back_whole_at_the_new_size(self):
        for title in REGIONS:
            self.assertIn(title, self.text)

    def test_no_wide_rows_are_left_over_from_the_old_layout(self):
        for line in self.terminal.rows():
            self.assertLessEqual(len(line.rstrip()), 60)


class NoResize(unittest.TestCase):
    def test_an_unchanged_size_draws_no_extra_full_screen(self):
        terminal = watched_run([(80, 24)], keys=("1", "T", "q"))
        clears = [event for event in terminal.events if event[0] == "clear"]
        self.assertEqual(len(clears), 1)  # the opening draw alone


if __name__ == "__main__":
    unittest.main()
