"""A Client that leaves its Stream rules on the Bench link leaves the next
Client to find a full rule table.

The device holds eight Stream rules and refuses instead of evicting, and only
a manager restart clears them. A bench tool run ten times over an afternoon
therefore stops being able to install anything, and the refusal looks like a
device fault rather than like the last run's litter. So the rules this Client
installed go away with the run, at interval -1, before the records close.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import command_ack, decode, from_device, heartbeat, payload_info

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]
ACCEPTED = from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                   mav.MAV_RESULT_ACCEPTED))


def rule_intervals(sent):
    return [(int(msg.param1), int(msg.param2))
            for msg in decode(sent)
            if msg.get_type() == "COMMAND_LONG"
            and msg.command == mav.MAV_CMD_SET_MESSAGE_INTERVAL]


def run_with(keys, extra):
    link = FakeLink(STARTUP + extra + [None])
    with tempfile.TemporaryDirectory() as run_dir:
        return session.run(link=link, keys=keys, clock=lambda: 0,
                           out=io.StringIO(), run_dir=run_dir)


class RulesLeaveWithTheRun(unittest.TestCase):
    def test_an_installed_rule_is_removed_at_exit(self):
        result = run_with(("r", session.WAIT), [None, ACCEPTED])
        self.assertEqual(rule_intervals(result.sent),
                         [(mav.MAVLINK_MSG_ID_PAYLOAD_STATE, 20_000),
                          (mav.MAVLINK_MSG_ID_PAYLOAD_STATE, -1)])

    def test_a_run_that_installed_nothing_removes_nothing(self):
        self.assertEqual(rule_intervals(run_with((), []).sent), [])

    def test_a_refused_rule_is_not_removed_because_it_was_never_installed(self):
        refused = from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                          mav.MAV_RESULT_TEMPORARILY_REJECTED))
        result = run_with(("r", session.WAIT), [None, refused])
        self.assertEqual(rule_intervals(result.sent),
                         [(mav.MAVLINK_MSG_ID_PAYLOAD_STATE, 20_000)])


if __name__ == "__main__":
    unittest.main()
