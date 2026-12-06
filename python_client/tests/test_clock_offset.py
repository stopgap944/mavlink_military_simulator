"""The clock offset from a TIMESYNC exchange, at times the test set rather
than times it measured.

The field convention is the firmware's and the interface control
document's, not the dialect's: the device answers only a request whose
tc1 is zero, echoes the request's ts1 into the reply's tc1, and carries
its own clock in nanoseconds in the reply's ts1. timesync.py writes down
the divergence and the open owner decision in issue #4.

The Testing Decisions put the clock and offset math behind the session
seam, so the assertions here are the run's outputs: the line it prints,
the metrics row it records, and the panel row an offset-corrected device
timestamp produces. The pure arithmetic keeps a few tests of its own
beside them."""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.clock import SteppedClock, best_estimate, estimate_offset
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, from_device,
                      heartbeat, payload_info, payload_state, timesync_reply)

BURST_USEC = 1_000_000  # the burst goes out one second past, host clock

# The request goes out at one second past on the host clock and is answered
# four milliseconds later. The device clock is five seconds since boot,
# which the firmware carries in nanoseconds.
REQUEST_USEC = 1_000_000
REPLY_USEC = 1_004_000
DEVICE_NSEC = 5_000_000_000


def clock_run(answers):
    """One run answering the clock burst with (marker, delay_usec,
    device_usec) triples, each landing at a time the test set."""
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None]
    at = [0, 0, BURST_USEC, BURST_USEC]
    for marker, delay_usec, device_usec in answers:
        inbound.append(from_device(timesync_reply(marker, device_usec)))
        at.append(BURST_USEC + delay_usec)
    inbound.append(None)
    at.append(BURST_USEC + answers[-1][1] if answers else BURST_USEC)
    clock = SteppedClock(start=0, step=0)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=ScheduledLink(inbound, at, clock),
                             keys=(session.WAIT,), clock=clock, out=out,
                             run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            rows = [json.loads(line) for line in fh]
    return out.getvalue(), [row for row in rows
                            if row.get("metric") == "clock"]


class OneExchangeThroughTheSeam(unittest.TestCase):
    def setUp(self):
        self.out, rows = clock_run(((1, 4_000, 5_000_000),))
        self.row = rows[-1]

    def test_the_offset_is_the_device_clock_against_the_midpoint(self):
        # Device 5.000000 s against the host midpoint 1.002000 s.
        self.assertEqual(self.row["offset_usec"], 3_998_000.0)
        self.assertIn("clock offset +3998.000 ms", self.out)

    def test_the_bound_is_half_the_round_trip_and_never_a_bare_offset(self):
        self.assertEqual(self.row["bound_usec"], 2_000.0)
        self.assertIn("bound +/- 2.000 ms", self.out)

    def test_the_estimate_serves_device_timestamps_too(self):
        # The same estimate that produced the line above carries device
        # timestamps back to the host clock - asserted through a panel
        # row in ADeviceTimestampOnThePanel.
        self.assertEqual(self.row["samples"], 1)


class ADeviceTimestampOnThePanel(unittest.TestCase):
    """The panel ages a row from the report's observation time carried
    back onto the host clock - device 5.5 s is host 1.502 s - so a report
    drawn half a second later reads 0.5 s old, not fresh off the wire."""

    def setUp(self):
        state = payload_state(12, 1)
        state.observation_time_usec = 5_500_000
        inbound = [from_device(heartbeat()), None,
                   from_device(payload_info(payload_id=12, function_id=1,
                                            function_label=b"release")),
                   None, from_device(timesync_reply(1, 5_000_000)), None,
                   from_device(state), None]
        at = [0, 0, BURST_USEC, BURST_USEC, REPLY_USEC, REPLY_USEC,
              2_002_000, 2_002_000]
        terminal = RecordingTerminal()
        clock = SteppedClock(start=0, step=0)
        panels = Panels(terminal, clock=clock)
        with tempfile.TemporaryDirectory() as run_dir:
            session.run(link=ScheduledLink(inbound, at, clock),
                        keys=(session.WAIT, session.WAIT), clock=clock,
                        out=io.StringIO(), run_dir=run_dir,
                        interface=panels)
        self.text = terminal.text()

    def test_the_row_ages_from_the_corrected_observation_time(self):
        self.assertIn("state 0.5 s ago", self.text)
        self.assertNotIn("state 0.0 s ago", self.text)


class SlowerAnswersThroughTheSeam(unittest.TestCase):
    def test_a_slower_answer_moves_the_midpoint_and_widens_the_bound(self):
        _out, rows = clock_run(((1, 8_000, 5_000_000),))
        self.assertEqual(rows[-1]["offset_usec"], 3_996_000.0)
        self.assertEqual(rows[-1]["bound_usec"], 4_000.0)


# Three answers to the burst at three different speeds. The second is the
# one to trust: two milliseconds round trip against eight and six.
ANSWERS = (
    (1, 8_000, 5_006_000),
    (2, 2_000, 6_000_000),
    (3, 6_000, 7_003_000),
)


class BestOfSeveralExchanges(unittest.TestCase):
    def setUp(self):
        self.out, rows = clock_run(ANSWERS)
        self.row = rows[-1]

    def test_the_best_estimate_is_the_lowest_round_trip_sample(self):
        self.assertEqual(self.row["offset_usec"], 4_999_000.0)
        self.assertEqual(self.row["bound_usec"], 1_000.0)
        self.assertIn("clock offset +4999.000 ms, bound +/- 1.000 ms",
                      self.out)

    def test_the_spread_of_the_round_trips_rides_along(self):
        self.assertEqual(self.row["spread_usec"], 6_000.0)
        self.assertEqual(self.row["samples"], 3)
        self.assertIn("spread 6.000 ms over 3 exchanges", self.out)

    def test_no_answers_is_no_estimate(self):
        out, rows = clock_run(((99, 2_000, 6_000_000),))
        self.assertEqual(rows, [])
        self.assertIn("no clock offset yet", out)


class TheArithmeticItself(unittest.TestCase):
    """The pure functions keep their own claims - the seam covers them
    through the run's outputs, but the midpoint and the bound are worth
    naming without a session."""

    def setUp(self):
        self.estimate = estimate_offset(REQUEST_USEC, REPLY_USEC,
                                        DEVICE_NSEC)

    def test_the_midpoint_guess_subtracts_to_the_offset(self):
        self.assertEqual(self.estimate.offset_usec, 3_998_000.0)

    def test_a_device_timestamp_reads_back_on_the_host_clock(self):
        # Device 5.5 s is host 1.502 s.
        self.assertEqual(self.estimate.device_to_host(5_500_000),
                         1_502_000.0)

    def test_no_exchanges_is_no_estimate(self):
        self.assertIsNone(best_estimate([]))


if __name__ == "__main__":
    unittest.main()
