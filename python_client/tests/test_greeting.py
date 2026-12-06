"""The greeting: one MAVLink 2 heartbeat from the session's identity.

Session seam: inbound frames and a key script in, no serial port and no
terminal; the assertions are the frames on the wire, the recorded rows and
the exit status.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink


def decode(frames):
    parser = mav.MAVLink(None, srcSystem=1, srcComponent=0)
    decoded = []
    for frame in frames:
        decoded.extend(parser.parse_buffer(bytes(frame)))
    return decoded


class Greeting(unittest.TestCase):
    def test_greets_with_one_mavlink2_heartbeat_under_the_session_identity(self):
        link = FakeLink([])
        with tempfile.TemporaryDirectory() as run_dir:
            result = session.run(link=link, keys=(), clock=lambda: 0,
                                 out=io.StringIO(), run_dir=run_dir)
        self.assertEqual(result.exit_status, 0)
        frames = decode(result.sent)
        self.assertEqual(frames[0].get_type(), "HEARTBEAT")
        self.assertEqual(result.sent[0][0], 0xFD)
        self.assertEqual((frames[0].get_srcSystem(),
                          frames[0].get_srcComponent()),
                         (session.DEFAULT_SYS_ID, session.DEFAULT_COMP_ID))


if __name__ == "__main__":
    unittest.main()
