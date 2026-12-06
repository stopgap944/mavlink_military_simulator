"""The periodic state rate is a ladder cycled by one key - 50, 25, 10, 1
hertz - and the choice is printed before the command goes out. There is no
typed numeric entry, so one press is one rule and no line editor exists: the
five presses below put exactly five Stream rules on the wire and nothing
else. The rule is a wildcard over Payloads and Functions, and every spare
goes out as zero because the firmware denies a query carrying NaN in a spare.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import (LogTerminal, LoggedLink, decode, from_device, heartbeat,
                      payload_info, printed_before)

LADDER_USEC = (20_000, 40_000, 100_000, 1_000_000, 20_000)

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]

# The three startup request messages precede any Stream rule on the wire, so
# the nth rule is the (3 + n)th COMMAND_LONG.
STARTUP_COMMANDS = 3


def rate_run(keys):
    link = FakeLink(list(STARTUP))
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    return result, out.getvalue()


def logged_rate_run(keys):
    log = []
    terminal = LogTerminal(log)
    link = LoggedLink(log, list(STARTUP))
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=terminal, run_dir=run_dir)
    return result, log, terminal.printed()


def rule_frames(sent):
    return [msg for msg in decode(sent)
            if msg.get_type() == "COMMAND_LONG"
            and msg.command == mav.MAV_CMD_SET_MESSAGE_INTERVAL]


def printed_before_rule(log, number):
    return printed_before(log, "COMMAND_LONG", STARTUP_COMMANDS + number)


class RateLadder(unittest.TestCase):
    def setUp(self):
        self.result, self.out = rate_run(("r", "r", "r", "r", "r"))
        self.commands = rule_frames(self.result.sent)

    def test_five_presses_cycle_the_ladder_and_wrap(self):
        self.assertEqual([int(cmd.param2) for cmd in self.commands],
                         list(LADDER_USEC) + [-1])

    def test_one_press_is_one_stream_rule(self):
        # five rungs out, and the rule that ends up installed comes back out
        self.assertEqual(len(self.commands), 6)

    def test_the_ladder_needs_no_typed_number(self):
        # No line editor: the only frames these five presses put on the wire
        # are the five Stream rules.
        others = [msg for msg in decode(self.result.sent)
                  if msg.get_type() == "COMMAND_LONG"
                  and msg.command != mav.MAV_CMD_SET_MESSAGE_INTERVAL]
        self.assertEqual(len(others), STARTUP_COMMANDS)

    def test_the_rule_names_the_periodic_state_report(self):
        for cmd in self.commands:
            self.assertEqual(int(cmd.param1),
                             mav.MAVLINK_MSG_ID_PAYLOAD_STATE)

    def test_the_rule_is_a_wildcard_with_zero_spares(self):
        for cmd in self.commands:
            for name in ("param3", "param4", "param5", "param6", "param7"):
                self.assertEqual(getattr(cmd, name), 0.0,
                                 "%s is not the zero wildcard" % name)

    def test_the_rule_is_aimed_at_the_manager_that_answered(self):
        for cmd in self.commands:
            self.assertEqual((cmd.target_system, cmd.target_component),
                             (2, 190))

    def test_the_first_press_announces_the_rate_it_installs(self):
        self.assertIn("50 Hz", self.out)

    def test_the_rate_is_shown_before_the_command_goes_out(self):
        _, log, printed = logged_rate_run(("r", "r"))
        self.assertIn("50 Hz", printed_before_rule(log, 1))
        self.assertIn("25 Hz", printed_before_rule(log, 2))
        self.assertNotIn("25 Hz", printed_before_rule(log, 1))


if __name__ == "__main__":
    unittest.main()
