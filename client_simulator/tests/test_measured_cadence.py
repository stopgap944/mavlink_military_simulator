"""Measured cadence and jitter, printed beside the rate the operator
installed, so an installed 50 hertz that arrives at about ten hertz is
visible rather than implied. Every number is measured on the injected host
clock and asserted against known values: the same arrivals at a different
absolute offset read the same, which the wall clock cannot promise. The
device's own tick caps one Function at about ten hertz whatever the rule
installs, and the panel says so rather than letting an installed 50 hertz
imply otherwise.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, from_device,
                      heartbeat, payload_info, payload_state)

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]


def cadence_run(arrivals, keys=("r", session.WAIT)):
    """Install the state rate, then let PAYLOAD_STATE arrive at the times
    given, each one its own link read so its stamped time is the one the
    test chose."""
    inbound = list(STARTUP) + [None] + [from_device(payload_state(12, 1))
                                        for _ in arrivals] + [None]
    at = [0] * (len(STARTUP) + 1) + list(arrivals) + [arrivals[-1]]
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, at, clock), keys=keys,
                    clock=clock, out=io.StringIO(), run_dir=run_dir,
                    interface=panels)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return panels, terminal.text(), metrics


def rate_line(text, kind="PAYLOAD_STATE"):
    for line in text.splitlines():
        if line.startswith(kind):
            return line
    return None


def cadence_row(metrics, kind="PAYLOAD_STATE"):
    rows = [row for row in metrics
            if row.get("metric") == "cadence" and row.get("kind") == kind]
    assert len(rows) == 1, metrics
    return rows[0]


STEADY = [0, 100_000, 200_000, 300_000, 400_000]
SQUEEZED = [0, 100_000, 200_000, 400_000]


class MeasuredBesideInstalled(unittest.TestCase):
    def setUp(self):
        self.panels, self.text, self.metrics = cadence_run(STEADY)
        self.line = rate_line(self.text)

    def test_measured_rate_and_jitter_print_beside_installed(self):
        self.assertEqual(self.line, "PAYLOAD_STATE  installed 50 Hz  "
                                    "delivered 10.0 Hz  jitter 0.0 ms  n=5")

    def test_an_installed_fifty_hertz_that_delivers_ten_is_visible(self):
        self.assertIn("installed 50 Hz", self.line)
        self.assertIn("delivered 10.0 Hz", self.line)

    def test_a_steady_schedule_reads_no_jitter(self):
        self.assertIn("jitter 0.0 ms", self.line)

    def test_the_tick_bound_is_stated_once_a_rule_is_on(self):
        self.assertIn("the device tick caps one Function at about 10 Hz",
                      self.text)

    def test_the_cadence_window_is_recorded(self):
        row = cadence_row(self.metrics)
        self.assertEqual((row["installed_interval_usec"], row["installed_hz"],
                          row["reports"], row["delivered_hz"],
                          row["jitter_usec"]),
                         (20_000, 50.0, 5, 10.0, 0.0))


class AShorterThanInstalledScheduleIsNotJitter(unittest.TestCase):
    def setUp(self):
        _, self.text, _ = cadence_run(SQUEEZED)
        self.line = rate_line(self.text)

    def test_an_uneven_schedule_reads_its_jitter(self):
        # Gaps of 100 ms, 100 ms and 200 ms: their average is 133.3 ms and
        # the widest departure from it is the 200 ms gap, 66.7 ms over.
        self.assertIn("jitter 66.7 ms", self.line)

    def test_the_shortfall_reads_as_a_rate_and_not_as_jitter(self):
        self.assertIn("installed 50 Hz  delivered 7.5 Hz", self.line)


class TheReadingIsAgainstTheInjectedClock(unittest.TestCase):
    def test_the_same_spacing_at_another_offset_reads_the_same(self):
        _, steady, _ = cadence_run(STEADY)
        _, offset, metrics = cadence_run(
            [usec + 5_000_000 for usec in STEADY])
        self.assertEqual(rate_line(offset), rate_line(steady))
        self.assertEqual(cadence_row(metrics)["delivered_hz"], 10.0)

    def test_one_report_reads_as_no_rate_yet(self):
        _, text, _ = cadence_run([100_000])
        self.assertEqual(rate_line(text), "PAYLOAD_STATE  installed 50 Hz  "
                                          "delivered -  jitter -  n=1")


if __name__ == "__main__":
    unittest.main()
