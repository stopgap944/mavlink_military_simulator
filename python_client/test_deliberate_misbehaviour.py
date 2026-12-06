"""The two deliberate misbehaviour keys, so a refusal is witnessed on the
wire instead of trusted from a host test, and the key legend that lists them.
"""
import io
import tempfile
import unittest

import mavlink_military as mav
import keymap
import session
from keymap import lookup
from transport import FakeLink
from wiretest import (decode, from_device, heartbeat, operation_status,
                      payload_info)

OPERATOR_CAUSED = "caused by this Client"


def one_function():
    return [from_device(heartbeat()), None,
            from_device(payload_info(payload_id=12, function_id=1,
                                     instance_epoch=7,
                                     function_label=b"release")),
            None]


def run_session(inbound, keys):
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    return result, out.getvalue()


def requests(result):
    return [m for m in decode(result.sent)
            if m.get_type() == "PAYLOAD_OPERATION_REQUEST"]


class StaleEpochKey(unittest.TestCase):
    def test_z_names_instance_epoch_zero(self):
        result, _ = run_session(one_function(), ("z",))
        self.assertEqual(requests(result)[0].instance_epoch, 0)

    def test_z_carries_the_selected_row_unchanged(self):
        result, _ = run_session(one_function(), ("z",))
        request = requests(result)[0]
        self.assertEqual((request.payload_id, request.function_id), (12, 1))

    def test_z_replays_the_operation_last_pressed_on_the_row(self):
        result, _ = run_session(one_function(), ("T", session.WAIT, "z"))
        self.assertEqual(requests(result)[-1].operation,
                         mav.PAYLOAD_OPERATION_ACTIVATE)

    def test_z_arms_before_anything_was_pressed(self):
        result, _ = run_session(one_function(), ("z",))
        self.assertEqual(requests(result)[0].operation,
                         mav.PAYLOAD_OPERATION_ARM)

    def test_z_witnesses_stale_instance_on_the_wire(self):
        _, out = run_session(
            one_function() + [from_device(operation_status(
                stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
                result=mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE,
                requested_instance_epoch=0, current_instance_epoch=7))],
            ("z",))
        self.assertIn("STALE_INSTANCE", out)
        self.assertIn(OPERATOR_CAUSED, out)


class ImpossibleTargetKey(unittest.TestCase):
    def test_n_names_a_payload_that_cannot_exist(self):
        result, _ = run_session(one_function(), ("n",))
        self.assertEqual(requests(result)[0].payload_id, 0)

    def test_n_keeps_the_selected_function(self):
        result, _ = run_session(one_function(), ("n",))
        self.assertEqual(requests(result)[0].function_id, 1)

    def test_n_witnesses_invalid_target_on_the_wire(self):
        _, out = run_session(
            one_function() + [from_device(operation_status(
                stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
                result=mav.PAYLOAD_OPERATION_RESULT_INVALID_TARGET,
                payload_id=0))],
            ("n",))
        self.assertIn("INVALID_TARGET", out)
        self.assertIn(OPERATOR_CAUSED, out)


class KeyLegend(unittest.TestCase):
    def setUp(self):
        self.legend = keymap.legend()

    def test_the_legend_lists_the_selectors_and_the_lifecycle_letters(self):
        for key in ("1", "p", "A", "T", "D", "S", "X", "q"):
            self.assertIn(key, self.legend)

    def test_the_legend_lists_both_deliberate_keys(self):
        self.assertIn("z", self.legend)
        self.assertIn("n", self.legend)

    def test_the_dash_space_stays_reserved_and_unclaimed(self):
        self.assertIn("reserved", self.legend)
        self.assertEqual(lookup("-s").kind, "report-toggle")
        self.assertTrue(all(not line.strip().startswith("-")
                            for line in self.legend.splitlines()
                            if "reserved" not in line))

    def test_the_legend_is_printed_for_a_run(self):
        _, out = run_session(one_function(), ())
        self.assertIn("key legend", out)


if __name__ == "__main__":
    unittest.main()
