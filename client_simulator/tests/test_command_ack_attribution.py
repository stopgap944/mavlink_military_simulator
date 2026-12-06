"""A COMMAND_ACK names the command it answers, so an acknowledgement is
attributed by command number - and, for a Stream rule, by the rule the
pending item remembers - never by the order the requests happened to go
out. A discovery request's acknowledgement landing after a Stream rule
command is read as discovery's, not as the rule's, and does not roll a
rule the device accepted back off the panel.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, command_ack,
                      from_device, heartbeat, payload_info)

STEP = 100_000
STARTUP_COMMANDS = 3

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]

# The three startup request messages are acknowledged before any Stream rule
# is asked for, so the discovery queue stands empty when the presses start.
STARTUP_ACKS = [from_device(command_ack(mav.MAV_CMD_REQUEST_MESSAGE, 0))
                for _ in range(STARTUP_COMMANDS)]

SET_MEASUREMENT = [from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                           mav.MAV_RESULT_ACCEPTED))]
LATE_DISCOVERY_ACK = [from_device(command_ack(
    mav.MAV_CMD_REQUEST_MESSAGE, mav.MAV_RESULT_TEMPORARILY_REJECTED))]


def attribution_run(keys, batches):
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


class ALateDiscoveryAck(unittest.TestCase):
    def setUp(self):
        # The Stream rule goes out first, then a discovery acknowledgement
        # lands late, then the rule's own ACCEPTED answer. The late
        # discovery answer must not be read as the rule's refusal.
        _panels, self.text, self.out, _result = attribution_run(
            ("-m", session.WAIT, session.WAIT),
            [None] + STARTUP_ACKS + [None] + LATE_DISCOVERY_ACK
            + SET_MEASUREMENT + [None])

    def test_the_rule_the_device_accepted_stays_installed(self):
        self.assertIn("PAYLOAD_MEASUREMENT  installed 10 Hz", self.text)

    def test_the_rule_the_device_accepted_keeps_its_region(self):
        self.assertIn("-- measurement", self.text)

    def test_no_refusal_is_reported(self):
        self.assertNotIn("refused", self.out)


class ARefusalGoesToItsOwnRule(unittest.TestCase):
    def setUp(self):
        # Two Stream rules pending; the refusal names only
        # MAV_CMD_SET_MESSAGE_INTERVAL, so it lands on the rule that went
        # out first and the second keeps its answer.
        _panels, self.text, self.out, _result = attribution_run(
            ("-m", "-i", session.WAIT, session.WAIT),
            [None] + STARTUP_ACKS + [None]
            + [from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                       mav.MAV_RESULT_TEMPORARILY_REJECTED))]
            + [from_device(command_ack(mav.MAV_CMD_SET_MESSAGE_INTERVAL,
                                       mav.MAV_RESULT_ACCEPTED))]
            + [None])

    def test_the_refused_rule_comes_off_the_panel(self):
        self.assertNotIn("-- measurement", self.text)

    def test_the_rule_that_was_accepted_stays_on_the_panel(self):
        self.assertIn("-- payload info", self.text)

    def test_the_refusal_names_the_rule_it_refused(self):
        self.assertIn("Stream rule PAYLOAD_MEASUREMENT refused", self.out)


if __name__ == "__main__":
    unittest.main()
