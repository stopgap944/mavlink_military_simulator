"""A re-press after TEMPORARILY_REJECTED resends the identical request
under the same key, as the protocol's one exception to the new-key retry
requires (generic_payload, Request Resent After No Room): the answer leaves
the outcome unknown, and a key the device already recorded answers from its
record instead of running the action twice. A press that changes anything
still takes a new key - including a refusal whose own status names an
epoch other than the row's, which the row adopts (a reflashed board
restarts at 1), so the re-press names a different Instance than the
refused request did.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import decode, from_device, heartbeat, operation_status, \
    payload_info


def temp_rejected(request_id=1):
    """A refusal of the epoch-7 Instance naming that same epoch as current:
    nothing restarted, so the row adopts nothing and the re-press is the
    identical request."""
    return from_device(operation_status(
        request_id=request_id,
        stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
        result=mav.PAYLOAD_OPERATION_RESULT_TEMPORARILY_REJECTED,
        requested_instance_epoch=7,
        current_instance_epoch=7))


def run_after_rejection(statuses, keys):
    """One Function on the wire and one batch per status to answer.

    The pump that follows each press delivers the next batch before the
    next key is read, so a press sees the refusal of the press before it.
    """
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        instance_epoch=7,
                                        function_label=b"release")),
               None]
    for status in statuses:
        inbound.extend([status, None])
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    return result, out.getvalue()


def operation_requests(result):
    return [m for m in decode(result.sent)
            if m.get_type() == "PAYLOAD_OPERATION_REQUEST"]


class SameKeyRetry(unittest.TestCase):
    def test_a_re_press_after_temporarily_rejected_keeps_the_key(self):
        result, _out = run_after_rejection([temp_rejected()], ("T", "T"))
        requests = operation_requests(result)
        self.assertEqual(len(requests), 2)
        self.assertEqual((requests[1].session_id, requests[1].request_id),
                         (requests[0].session_id, requests[0].request_id))

    def test_the_resend_is_the_identical_request(self):
        result, _ = run_after_rejection([temp_rejected()], ("T", "T"))
        first, second = operation_requests(result)
        for field in ("operation", "payload_id", "function_id",
                      "instance_epoch", "descriptor_revision"):
            self.assertEqual(getattr(second, field),
                             getattr(first, field), field)

    def test_the_resend_is_announced_as_a_resend(self):
        _result, out = run_after_rejection([temp_rejected()], ("T", "T"))
        self.assertIn("resend ACTIVATE payload 12 function 1", out)

    def test_the_answer_to_the_resend_acknowledges_the_resend(self):
        # The device answers the same key again - COMPLETED for the run the
        # re-press finally got recorded. It belongs to the resend press, so
        # it reads as that press's acknowledgement, not as a stage report
        # on the refused one.
        completed = from_device(operation_status(
            request_id=1,
            stage=mav.PAYLOAD_OPERATION_STAGE_COMPLETED,
            result=mav.PAYLOAD_OPERATION_RESULT_SUCCESS,
            requested_instance_epoch=7,
            current_instance_epoch=7))
        _result, out = run_after_rejection([temp_rejected(), completed],
                                           ("T", "T"))
        self.assertIn("acknowledgement ACTIVATE request 1: COMPLETED", out)

    def test_a_third_press_with_the_resend_unanswered_takes_a_new_key(self):
        # The refusal was answered once, its resend not at all: the newest
        # request on the wire is the unanswered one, so the third press is a
        # new request under a new key, not a second reuse of the refused
        # request's key - scanning back over the open resend would put two
        # live requests on the wire under one key.
        result, _ = run_after_rejection([temp_rejected()], ("T", "T", "T"))
        requests = operation_requests(result)
        self.assertEqual([request.request_id for request in requests],
                         [1, 1, 2])

    def test_a_press_of_another_operation_after_a_rejection_is_a_new_key(self):
        result, _ = run_after_rejection([temp_rejected()], ("T", "A"))
        requests = operation_requests(result)
        self.assertEqual(requests[1].operation, mav.PAYLOAD_OPERATION_ARM)
        self.assertNotEqual(requests[1].request_id, requests[0].request_id)

    def test_a_defective_replay_after_a_rejection_is_a_new_key(self):
        # The deliberate bad-Payload key changes the request, so it is a
        # different request under a new key, not the same-key resend.
        result, _ = run_after_rejection([temp_rejected()], ("T", "n"))
        requests = operation_requests(result)
        self.assertEqual(requests[1].payload_id, 0)
        self.assertNotEqual(requests[1].request_id, requests[0].request_id)

    def test_a_rejection_whose_status_adopts_a_new_epoch_takes_a_new_key(self):
        # The two PRs' interaction: the refusal's own status names an epoch
        # other than the row's - a reflashed board restarts at 1 - the row
        # adopts it, and the re-press names that adopted epoch - a different
        # Instance, so not the identical request, so a new key
        # (generic_payload, Repeated Requests and Records: only the
        # identical request goes back under the same key).
        moved = from_device(operation_status(
            request_id=1,
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_TEMPORARILY_REJECTED,
            requested_instance_epoch=7,
            current_instance_epoch=1))
        result, out = run_after_rejection([moved], ("T", "T"))
        requests = operation_requests(result)
        self.assertEqual([request.request_id for request in requests], [1, 2])
        self.assertEqual(requests[1].instance_epoch, 1)
        self.assertIn("epoch 7 -> 1 adopted", out)
        self.assertIn("\nsend ACTIVATE payload 12 function 1 "
                      "epoch 1 request 2", out)


class NewKeyOtherwise(unittest.TestCase):
    def test_a_re_press_after_a_completed_run_keeps_the_old_behaviour(self):
        completed = from_device(operation_status(
            request_id=1,
            stage=mav.PAYLOAD_OPERATION_STAGE_COMPLETED,
            result=mav.PAYLOAD_OPERATION_RESULT_SUCCESS,
            requested_instance_epoch=7,
            current_instance_epoch=7))
        result, _ = run_after_rejection([completed], ("T", "T"))
        requests = operation_requests(result)
        self.assertNotEqual(requests[1].request_id, requests[0].request_id)


if __name__ == "__main__":
    unittest.main()
