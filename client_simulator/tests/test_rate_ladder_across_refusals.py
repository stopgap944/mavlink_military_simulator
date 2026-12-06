"""The rate ladder is the operator's cycle, not the device's answer.

This bench refuses a 50 hertz wildcard state rule - the budget is 200 frames
per second and a wildcard is charged at four records - so the first rung comes
back TEMPORARILY_REJECTED. A ladder that recomputed its next rung from the rate
the device actually accepted would offer 50 hertz again, and again, and an
operator driving the live Bench link could never reach a rung the bench will
take. The refusal is reported; the cycle goes on.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import command_ack, decode, from_device, heartbeat, payload_info

REFUSED = from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                  mav.MAV_RESULT_TEMPORARILY_REJECTED))

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]


def ladder_run(keys, answers):
    # One acknowledgement per press, each in its own batch: the pump stops at
    # the idle marker, so a batch that holds two acks hands the second one to a
    # press that has not happened yet.
    batches = []
    for answer in answers:
        batches += [answer, None]
    link = FakeLink(STARTUP + batches)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0, out=out,
                             run_dir=run_dir)
    # The ladder only: a rule the run takes back off the link at exit is a
    # different behaviour, pinned in test_stream_rules_leave_with_the_run.
    return out.getvalue(), [
        msg for msg in decode(result.sent)
        if msg.get_type() == "COMMAND_LONG"
        and msg.command == mav.MAV_CMD_SET_MESSAGE_INTERVAL
        and int(msg.param2) >= 0]


class LadderAcrossRefusals(unittest.TestCase):
    def setUp(self):
        self.out, self.rules = ladder_run(
            ("r", session.WAIT, "r", session.WAIT, "r", session.WAIT),
            [REFUSED, REFUSED, REFUSED])

    def test_a_refused_rung_still_advances_the_ladder(self):
        self.assertEqual([int(msg.param2) for msg in self.rules],
                         [20_000, 40_000, 100_000])

    def test_the_rung_about_to_go_out_is_printed_before_it_goes_out(self):
        printed = [line for line in self.out.splitlines()
                   if line.startswith("set state Stream rule to")]
        self.assertEqual(len(printed), 3)
        self.assertIn("25 Hz", printed[1])
        self.assertIn("10 Hz", printed[2])


if __name__ == "__main__":
    unittest.main()
