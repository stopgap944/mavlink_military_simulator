"""Discovery runs in the documented order, with zero spares, in MAVLink 2
only, under one identity.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import decode


def run_session(**kwargs):
    link = FakeLink([])
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=(), clock=lambda: 0,
                             out=io.StringIO(), run_dir=run_dir, **kwargs)
    return result


class DiscoveryOrder(unittest.TestCase):
    def setUp(self):
        self.frames = decode(run_session().sent)
        self.commands = [f for f in self.frames
                         if f.get_type() == "COMMAND_LONG"]

    def test_three_request_messages_in_the_documented_order(self):
        self.assertEqual([f.param1 for f in self.commands],
                         [mav.MAVLINK_MSG_ID_COMPONENT_METADATA,
                          mav.MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
                          mav.MAVLINK_MSG_ID_PAYLOAD_INFO])
        for command in self.commands:
            self.assertEqual(command.command, mav.MAV_CMD_REQUEST_MESSAGE)

    def test_the_wildcard_info_request_carries_zero_selectors(self):
        info = self.commands[-1]
        self.assertEqual((info.param2, info.param3), (0, 0))

    def test_query_spares_go_out_as_zero_never_nan(self):
        # The firmware answers a query carrying NaN in a spare with
        # MAV_RESULT_DENIED and sends nothing; pymavlink's default is NaN.
        for command in self.commands:
            for name in ("param2", "param3", "param4", "param5",
                         "param6", "param7"):
                self.assertEqual(getattr(command, name), 0.0,
                                 "%s spare %s is not zero" %
                                 (command.param1, name))

    def test_every_frame_goes_out_in_mavlink_2(self):
        result = run_session()
        self.assertTrue(result.sent)
        for frame in result.sent:
            self.assertEqual(frame[0], 0xFD)

    def test_one_identity_covers_the_beat_and_every_query(self):
        result = run_session(comp_id=17)
        for msg in decode(result.sent):
            self.assertEqual(msg.get_srcSystem(), 1)
            self.assertEqual(msg.get_srcComponent(), 17)


if __name__ == "__main__":
    unittest.main()
