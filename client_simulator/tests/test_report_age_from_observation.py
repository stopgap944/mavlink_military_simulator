"""The panel ages a Function row from the report's own observation time,
read back onto the host clock through the clock estimate - the client
guide's section 9 obligation to "age reports from observation_time_usec
on the instance-monotonic basis". A report the host only now receives
but the device observed long ago is that old, not fresh. Where the
session holds no estimate yet the age falls back to host arrival, and
the three states - never reported, current, stale - stay three states.

A restarted report_sequence is read as the new Instance the guide says
it means, and re-discovery runs for it.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from bench_client.transport import FakeLink
from wiretest import (RecordingTerminal, ScheduledLink, decode, from_device,
                      heartbeat, payload_info, payload_state, timesync_reply)

BURST_USEC = 1_000_000
REPLY_USEC = 1_002_000
DEVICE_NSEC = 11_001_000_000  # offset: device is exactly 10 s ahead
STATE_USEC = 20_000_000
OBSERVED_USEC = 19_000_000  # device clock: 9.0 s host-side, 11.0 s old


def observed_state():
    state = payload_state(12, 1, valid_for_msec=1000)
    state.observation_time_usec = OBSERVED_USEC
    return state


def ageing_run(with_estimate=True):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None]
    at = [0, 0, BURST_USEC, BURST_USEC]
    if with_estimate:
        inbound.append(from_device(timesync_reply(1, DEVICE_NSEC // 1000)))
        at.append(REPLY_USEC)
    inbound.append(None)
    at.append(REPLY_USEC if with_estimate else BURST_USEC)
    inbound.append(from_device(observed_state()))
    at.append(STATE_USEC)
    inbound.append(None)
    at.append(STATE_USEC)
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, at, clock),
                    keys=(session.WAIT, session.WAIT), clock=clock,
                    out=io.StringIO(), run_dir=run_dir, interface=panels)
    return terminal.text()


def function_row(text):
    for line in text.splitlines():
        if line.startswith(">1 payload 12 function 1"):
            return line.strip()
    return None


class AgedByTheObservationTime(unittest.TestCase):
    def setUp(self):
        self.row = function_row(ageing_run())

    def test_a_report_observed_long_ago_ages_from_the_observation(self):
        # Observed at 19.0 s on the device clock, which the offset puts at
        # 9.0 s host-side: 11.0 s old at the 20.0 s draw, past its 1 s
        # validity - not 0.0 s fresh as its arrival would read.
        self.assertIn("STALE 11.0 s ago past 1 s validity", self.row)

    def test_the_three_states_stay_distinguishable(self):
        self.assertNotIn("never reported", self.row)
        self.assertIn("STALE", self.row)


class AgedByArrivalWithoutAnEstimate(unittest.TestCase):
    def test_the_same_report_ages_from_host_arrival(self):
        row = function_row(ageing_run(with_estimate=False))
        self.assertIn("state 0.0 s ago", row)
        self.assertNotIn("STALE", row)


def sequence_run(sequences):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None]
    for sequence in sequences:
        inbound.append(from_device(payload_state(12, 1,
                                                report_sequence=sequence)))
        inbound.append(None)
    with tempfile.TemporaryDirectory() as run_dir:
        out = io.StringIO()
        result = session.run(link=FakeLink(inbound),
                             keys=(session.WAIT,) * len(sequences),
                             clock=lambda: 0, out=out, run_dir=run_dir)
    return out.getvalue(), result


def info_requests(sent):
    return [m for m in decode(sent)
            if m.get_type() == "COMMAND_LONG"
            and m.command == mav.MAV_CMD_REQUEST_MESSAGE
            and int(m.param1) == mav.MAVLINK_MSG_ID_PAYLOAD_INFO]


class ARestartedReportSequence(unittest.TestCase):
    """The guide's obligation 10: a restarted report_sequence means a new
    Instance - so it re-discovers, epoch move or not."""

    def test_a_restarted_sequence_asks_the_wire_again(self):
        out, result = sequence_run((5, 2))
        self.assertIn("report_sequence restarted 5 -> 2", out)
        self.assertEqual(len(info_requests(result.sent)), 2)

    def test_a_rising_sequence_asks_nothing(self):
        out, result = sequence_run((1, 2))
        self.assertNotIn("re-discovery", out)
        self.assertEqual(len(info_requests(result.sent)), 1)


if __name__ == "__main__":
    unittest.main()
