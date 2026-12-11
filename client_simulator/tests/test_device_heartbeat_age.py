"""The device panel shows the age of the device's own heartbeat, so a
silent link reads as link-down rather than as a slow device: the reading
comes from the beat, not from this Client's own traffic. The clock is
injected, so the ages and the threshold are asserted, not measured.
"""
import io
import tempfile
import unittest

from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, from_device,
                      heartbeat, payload_info, payload_state)


def beat_run(inbound, at, keys):
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    marks = []

    def observe(key, sent, exchanges):
        marks.append(len(terminal.events))

    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, at, clock), keys=keys,
                    clock=clock, out=io.StringIO(), run_dir=run_dir,
                    interface=panels, observe=observe)
    return panels, terminal, marks


def ageing_run():
    """One heartbeat at zero, then state reports - but no further beat -
    drawn at two and a half seconds, then at four."""
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None, None,
               from_device(payload_state(12, 1)), None,
               from_device(payload_state(12, 1, report_sequence=2)), None]
    at = [0, 0, 0, 0, 0, 2_500_000, 2_500_000, 4_000_000, 4_000_000]
    return beat_run(inbound, at, (session.WAIT, session.WAIT, session.WAIT))


class HeartbeatAge(unittest.TestCase):
    def setUp(self):
        self.panels, self.terminal, self.marks = ageing_run()
        self.at_two_and_a_half = self.terminal.text_at(self.marks[1])
        self.at_four = self.terminal.text()

    def test_the_panel_shows_the_age_of_the_devices_own_heartbeat(self):
        self.assertIn("heartbeat 2.5 s old", self.at_two_and_a_half)

    def test_a_beat_inside_the_threshold_still_reads_link_up(self):
        self.assertIn("LINK UP", self.at_two_and_a_half)

    def test_a_silent_link_reads_link_down(self):
        self.assertIn("heartbeat 4.0 s old", self.at_four)
        self.assertIn("LINK DOWN", self.at_four)

    def test_link_down_is_not_read_as_a_slow_device(self):
        # The device kept reporting the whole time; it was the beat that
        # died, and the panel says link-down anyway.
        self.assertIn("LINK DOWN", self.at_four)
        self.assertIn("state 0.0 s ago", self.at_four)


class NoBeatEver(unittest.TestCase):
    def test_a_device_that_never_beat_reads_link_down_from_the_start(self):
        inbound = [from_device(payload_info(payload_id=12, function_id=1)),
                   None]
        _, terminal, _ = beat_run(inbound, [0, 0], ())
        text = terminal.text()
        self.assertIn("device sys 2 comp 190", text)
        self.assertIn("no heartbeat", text)
        self.assertIn("LINK DOWN", text)


if __name__ == "__main__":
    unittest.main()
