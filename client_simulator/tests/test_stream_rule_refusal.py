"""A rule the device cannot schedule - the bench budget is 200 frames per
second, six on the dropper row, and the rule table holds eight entries -
comes back COMMAND_ACK with result TEMPORARILY_REJECTED and changes nothing
on the device. The Client
reports the refusal and puts its own record back where it was, so a rule the
device never scheduled is not shown as one that is: the region goes away
again, the rates read what the device has, and a refused rate change leaves
the rate that is really installed.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, command_ack, decode,
                      from_device, heartbeat, payload_info)

STEP = 100_000
STARTUP_COMMANDS = 3

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]

# The three startup request messages are answered before any Stream rule is
# asked for, so the acknowledgements arrive in the order they were sent.
STARTUP_ACKS = [from_device(command_ack(mav.MAV_CMD_REQUEST_MESSAGE, 0))
                for _ in range(STARTUP_COMMANDS)]

ACKED = [from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                 mav.MAV_RESULT_ACCEPTED))]
REFUSED = [from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                   mav.MAV_RESULT_TEMPORARILY_REJECTED))]


def refusal_run(keys, batches):
    inbound = list(STARTUP) + batches
    at = ([0] * len(STARTUP)
          + [STEP * (inbound[len(STARTUP):index].count(None) + 1)
             for index in range(len(STARTUP), len(inbound))])
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=ScheduledLink(inbound, at, clock),
                             keys=keys, clock=clock, out=out,
                             run_dir=run_dir, interface=panels)
    return panels, terminal.text(), out.getvalue(), result


class RefusalIsReported(unittest.TestCase):
    def setUp(self):
        self.panels, self.text, self.out, _ = refusal_run(
            ("-m", session.WAIT, session.WAIT),
            [None] + STARTUP_ACKS + [None] + REFUSED + [None])

    def test_the_refusal_is_reported_with_the_devices_result(self):
        self.assertIn("PAYLOAD_MEASUREMENT", self.out)
        self.assertIn("TEMPORARILY_REJECTED", self.out)

    def test_the_refusal_says_the_device_kept_what_it_had(self):
        self.assertIn("nothing changed on the device", self.out)

    def test_the_budget_refusal_reads_as_arithmetic_not_a_link_fault(self):
        # TEMPORARILY_REJECTED is the guide's capacity answer (Command
        # Results): the schedule's worst case does not fit the row's
        # periodic budget, or the rule table is full. The line says so.
        self.assertIn("worst-case load does not fit the bench link's "
                      "periodic budget", self.out)

    def test_another_result_is_not_reported_as_the_budget(self):
        _, _, out, _ = refusal_run(
            ("-m", session.WAIT, session.WAIT),
            [None] + STARTUP_ACKS + [None]
            + [from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                       mav.MAV_RESULT_FAILED))] + [None])
        self.assertIn("FAILED", out)
        self.assertNotIn("budget", out)

    def test_a_refused_rule_adds_no_region(self):
        self.assertNotIn("-- measurement", self.text)

    def test_a_refused_rule_reads_as_no_rule_on_the_rates(self):
        self.assertIn("PAYLOAD_MEASUREMENT  no rule", self.text)

    def test_an_accepted_rule_still_reads_as_installed(self):
        _, text, _, _ = refusal_run(
            ("-m", session.WAIT, session.WAIT),
            [None] + STARTUP_ACKS + [None] + ACKED + [None])
        self.assertIn("PAYLOAD_MEASUREMENT  installed 1 Hz", text)
        self.assertIn("-- measurement", text)


class RefusedRateChangeKeepsTheInstalledRate(unittest.TestCase):
    def setUp(self):
        self.panels, self.text, self.out, _ = refusal_run(
            ("r", session.WAIT, "r", session.WAIT, session.WAIT),
            [None] + STARTUP_ACKS + [None] + ACKED + [None] + REFUSED
            + [None])

    def test_the_refused_rung_is_reported(self):
        self.assertIn("TEMPORARILY_REJECTED", self.out)

    def test_the_rates_keep_the_rate_the_device_accepted(self):
        self.assertIn("PAYLOAD_STATE  installed 50 Hz", self.text)
        self.assertNotIn("installed 25 Hz", self.text)

    def test_the_ladder_moves_on_past_a_refused_rung(self):
        # The cycle is the operator's: the refused 25 Hz is reported and the
        # next press offers 10 Hz, so a bench that will not take the top rungs
        # can still be cycled down to one it will take.
        panels, text, _, result = refusal_run(
            ("r", session.WAIT, "r", session.WAIT, "r", session.WAIT,
             session.WAIT),
            [None] + STARTUP_ACKS + [None] + ACKED + [None] + REFUSED
            + [None] + ACKED + [None])
        rules = [msg for msg in _rule_frames(result.sent)
                 if int(msg.param1) == mav.MAVLINK_MSG_ID_PAYLOAD_STATE]
        self.assertEqual([int(msg.param2) for msg in rules],
                         [20_000, 40_000, 100_000, -1])
        self.assertIn("PAYLOAD_STATE  installed 10 Hz", text)


def _rule_frames(sent):
    return [msg for msg in decode(sent)
            if msg.get_type() == "COMMAND_LONG"
            and msg.command == mav.MAV_CMD_SET_MESSAGE_INTERVAL]


if __name__ == "__main__":
    unittest.main()
