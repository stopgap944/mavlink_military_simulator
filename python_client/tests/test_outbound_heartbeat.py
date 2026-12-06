"""The outbound heartbeat runs at one hertz from the loop's own timeout -
pattern deck 08-time: "HEARTBEAT runs both ways at 1 Hz". The greeting
beat opens the run; after it the beat rides the session's steps, driven
by the injected clock so the cadence is asserted, not measured. The
device ignores inbound heartbeats - its link-up signal is the modem line
state - so this beat exists for real peers and gateways holding the
same Bench link open."""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from wiretest import ScheduledLink, decode, from_device, heartbeat, \
    payload_info

# One discovery, then three idle steps scheduled at 1.2 s, 1.7 s and
# 2.5 s, and a fourth after the schedule runs out.
INBOUND = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None, None, None, None]
AT = [0, 0, 0, 0, 1_200_000, 1_700_000, 2_500_000]


def beat_run(keys, at=AT):
    clock = SteppedClock(start=0, step=0)
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=ScheduledLink(list(INBOUND), list(at),
                                                clock),
                             keys=keys, clock=clock, out=io.StringIO(),
                             run_dir=run_dir)
    return [m for m in decode(result.sent) if m.get_type() == "HEARTBEAT"]


class TheOutboundBeat(unittest.TestCase):
    def test_the_beat_runs_once_per_second_of_steps(self):
        beats = beat_run((session.WAIT, session.WAIT, session.WAIT,
                          session.WAIT))
        # Greeting at zero, a beat past the first second, none inside the
        # next one, another once the second since that beat has run out.
        self.assertEqual(len(beats), 3)

    def test_no_second_beat_inside_one_second(self):
        beats = beat_run((session.WAIT,), at=[0, 0, 0, 0, 500_000])
        self.assertEqual(len(beats), 1)

    def test_the_beat_carries_the_sessions_identity(self):
        beats = beat_run((session.WAIT, session.WAIT, session.WAIT,
                          session.WAIT))
        for beat in beats:
            self.assertEqual((beat.get_srcSystem(), beat.get_srcComponent()),
                             (session.DEFAULT_SYS_ID,
                              session.DEFAULT_COMP_ID))
            self.assertEqual(beat.type, mav.MAV_TYPE_QUADROTOR)


if __name__ == "__main__":
    unittest.main()
