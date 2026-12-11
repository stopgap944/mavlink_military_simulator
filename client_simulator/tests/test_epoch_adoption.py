"""The epoch a status names is adopted (client guide section 13): a
PAYLOAD_OPERATION_STATUS answering a request this Client sent moves the
Function row to its `current_instance_epoch` - whatever its value, 0
adopting nothing - so the next press names the live Instance without waiting
for the re-discovery sweep (contract §12's saving). A status that answers no
request this Client sent adopts nothing, and a refused request is never
carried over: only the row's epoch moves.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import (decode, from_device, heartbeat, operation_status,
                      payload_info)


def one_function(epoch=7):
    return [from_device(heartbeat()), None,
            from_device(payload_info(payload_id=12, function_id=1,
                                     instance_epoch=epoch,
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


def stale_refusal(current_instance_epoch):
    return from_device(operation_status(
        stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
        result=mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE,
        requested_instance_epoch=7,
        current_instance_epoch=current_instance_epoch))


class StatusAdoptsItsEpoch(unittest.TestCase):
    def test_a_stale_refusal_moves_the_row_to_the_named_epoch(self):
        result, _ = run_session(one_function(epoch=7) + [stale_refusal(9)],
                                ("T",))
        self.assertEqual(
            result.catalogue.rows[(12, 1)].instance_epoch, 9)

    def test_the_next_press_names_the_adopted_epoch(self):
        result, _ = run_session(one_function(epoch=7) + [stale_refusal(9)],
                                ("T", session.WAIT, "T"))
        self.assertEqual(requests(result)[-1].instance_epoch, 9)

    def test_the_adoption_is_said(self):
        _, out = run_session(one_function(epoch=7) + [stale_refusal(9)],
                             ("T",))
        self.assertIn("epoch 7 -> 9 adopted", out)

    def test_zero_names_no_epoch_and_adopts_nothing(self):
        result, _ = run_session(one_function(epoch=7) + [stale_refusal(0)],
                                ("T",))
        self.assertEqual(
            result.catalogue.rows[(12, 1)].instance_epoch, 7)

    def test_a_status_answering_another_requester_adopts_nothing(self):
        result, _ = run_session(
            one_function(epoch=7) + [from_device(operation_status(
                stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
                result=mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE,
                current_instance_epoch=42, requester_component_id=9))],
            ("T",))
        self.assertEqual(
            result.catalogue.rows[(12, 1)].instance_epoch, 7)

    def test_a_status_for_an_untracked_row_adopts_nothing(self):
        # The impossible-target press: payload 0 names no row.
        result, _ = run_session(
            one_function(epoch=7) + [from_device(operation_status(
                stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
                result=mav.PAYLOAD_OPERATION_RESULT_INVALID_TARGET,
                payload_id=0, current_instance_epoch=42))],
            ("n",))
        self.assertEqual(
            result.catalogue.rows[(12, 1)].instance_epoch, 7)


if __name__ == "__main__":
    unittest.main()
