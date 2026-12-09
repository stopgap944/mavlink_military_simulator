"""Stream rules ride out a device restart. `manager_epoch` changes whenever
the reporting payload manager restarts and not on an instance-only restart,
and a manager restart clears the device's Stream rules, so the Client puts
the rules it wants back on the wire - the documented Client obligation. The
two restarts are told apart: an instance-only restart rediscovers the
catalogue and installs nothing new, because the manager kept its rules.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import (decode, from_device, heartbeat, payload_catalogue_status,
                      payload_info, payload_state)

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]


def epoch_run(keys, batches):
    link = FakeLink(list(STARTUP) + batches)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    return result, out.getvalue()


def rule_frames(sent):
    return [(int(msg.param1), int(msg.param2)) for msg in decode(sent)
            if msg.get_type() == "COMMAND_LONG"
            and msg.command == mav.MAV_CMD_SET_MESSAGE_INTERVAL]


STATE = mav.MAVLINK_MSG_ID_PAYLOAD_STATE
MEASUREMENT = mav.MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT


class ManagerEpochMove(unittest.TestCase):
    def setUp(self):
        self.result, self.out = epoch_run(
            ("r", "-m", session.WAIT, session.WAIT),
            [None, None,
             from_device(payload_catalogue_status(manager_epoch=1)), None,
             from_device(payload_catalogue_status(manager_epoch=2)), None])
        self.rules = rule_frames(self.result.sent)

    def test_the_move_names_the_two_epochs_and_what_goes_back_on(self):
        self.assertIn("manager epoch moved 1 -> 2", self.out)
        self.assertIn("reinstalling 2 Stream rules", self.out)

    def test_every_rule_on_it_goes_back_out_at_its_own_interval(self):
        self.assertEqual(self.rules,
                         [(STATE, 20_000), (MEASUREMENT, 1_000_000),
                          (STATE, 20_000), (MEASUREMENT, 1_000_000),
                          (STATE, -1), (MEASUREMENT, -1)])

    def test_the_reinstalled_rules_are_wildcards_with_zero_spares(self):
        for msg in decode(self.result.sent):
            if (msg.get_type() == "COMMAND_LONG"
                    and msg.command == mav.MAV_CMD_SET_MESSAGE_INTERVAL):
                for name in ("param3", "param4", "param5", "param6",
                             "param7"):
                    self.assertEqual(getattr(msg, name), 0.0,
                                     "%s is not the zero wildcard" % name)


class FirstEpochSeenIsNotAMove(unittest.TestCase):
    def test_the_first_manager_epoch_read_installs_nothing_extra(self):
        result, out = epoch_run(
            ("r", session.WAIT, session.WAIT),
            [None,
             from_device(payload_catalogue_status(manager_epoch=1)), None])
        self.assertEqual(rule_frames(result.sent),
                         [(STATE, 20_000), (STATE, -1)])
        self.assertNotIn("reinstalling", out)


class AnInstanceOnlyRestartKeepsTheRules(unittest.TestCase):
    def setUp(self):
        self.result, self.out = epoch_run(
            ("r", "-m", session.WAIT, session.WAIT),
            [None, None,
             from_device(payload_catalogue_status(manager_epoch=1)), None,
             from_device(payload_state(12, 1, instance_epoch=2)), None])

    def test_an_instance_only_restart_installs_nothing_new(self):
        self.assertEqual(rule_frames(self.result.sent),
                         [(STATE, 20_000), (MEASUREMENT, 1_000_000),
                          (STATE, -1), (MEASUREMENT, -1)])

    def test_an_instance_only_restart_says_nothing_about_reinstalling(self):
        self.assertNotIn("reinstalling", self.out)

    def test_an_instance_only_restart_still_rediscovers(self):
        self.assertIn("re-discovery", self.out)


if __name__ == "__main__":
    unittest.main()
