"""One letter drives one lifecycle change: the operation rides
PAYLOAD_OPERATION_REQUEST and `X` rides PAYLOAD_OPERATION_CANCEL, never
COMMAND_ACK.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import decode, from_device, heartbeat, payload_info, \
    payload_state


def run_session(inbound, keys):
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    return result, out.getvalue()


def one_function():
    return [from_device(heartbeat()), None,
            from_device(payload_info(payload_id=12, function_id=1,
                                     instance_epoch=7,
                                     function_label=b"release")),
            None]


def frames(result, kind):
    return [m for m in decode(result.sent) if m.get_type() == kind]


def operation_of(result):
    requests = frames(result, "PAYLOAD_OPERATION_REQUEST")
    assert len(requests) == 1, requests
    return requests[0]


class LifecycleKeys(unittest.TestCase):
    def test_A_arms_the_selected_function(self):
        result, _ = run_session(one_function(), ("A",))
        self.assertEqual(operation_of(result).operation,
                         mav.PAYLOAD_OPERATION_ARM)

    def test_T_activate_D_deactivate_S_disarm(self):
        for key, expected in (("T", mav.PAYLOAD_OPERATION_ACTIVATE),
                              ("D", mav.PAYLOAD_OPERATION_DEACTIVATE),
                              ("S", mav.PAYLOAD_OPERATION_DISARM)):
            result, _ = run_session(one_function(), (key,))
            self.assertEqual(operation_of(result).operation, expected, key)

    def test_the_request_addresses_the_selected_row_and_its_epoch(self):
        request = operation_of(run_session(one_function(), ("T",))[0])
        self.assertEqual((request.payload_id, request.function_id), (12, 1))
        self.assertEqual(request.instance_epoch, 7)

    def test_the_request_carries_the_client_identity_and_a_fresh_request_id(
            self):
        result, _ = run_session(one_function(), ("A", session.WAIT, "A"))
        requests = frames(result, "PAYLOAD_OPERATION_REQUEST")
        self.assertEqual(len(requests), 2)
        for request in requests:
            self.assertEqual((request.requester_system_id,
                              request.requester_component_id),
                         (session.DEFAULT_SYS_ID, session.DEFAULT_COMP_ID))
            self.assertNotEqual(request.session_id, 0)
        self.assertNotEqual(requests[0].request_id, requests[1].request_id)

    def test_the_generic_operation_leaves_every_profile_field_zero(self):
        request = operation_of(run_session(one_function(), ("T",))[0])
        for name in ("profile_version", "action_id", "property_id",
                     "binding_id", "input_len"):
            self.assertEqual(getattr(request, name), 0, name)

    def test_the_request_is_aimed_at_the_device_that_answered(self):
        request = operation_of(run_session(one_function(), ("T",))[0])
        self.assertEqual((request.target_system, request.target_component),
                         (2, 190))

    def test_a_row_built_from_state_reports_names_the_reported_epoch(self):
        # Rung three has no PAYLOAD_INFO, so the epoch the row was built from
        # is the only epoch the operator can send.
        inbound = [from_device(heartbeat()), None,
                   from_device(payload_state(12, 3, instance_epoch=44)), None]
        request = operation_of(run_session(inbound, ("T",))[0])
        self.assertEqual((request.payload_id, request.function_id), (12, 3))
        self.assertEqual(request.instance_epoch, 44)

    def test_an_operation_with_nothing_selected_sends_nothing(self):
        result, out = run_session([from_device(heartbeat()), None], ("A",))
        self.assertEqual(frames(result, "PAYLOAD_OPERATION_REQUEST"), [])
        self.assertIn("nothing selected", out)


class CancelKey(unittest.TestCase):
    def test_X_cancels_the_request_the_last_letter_started(self):
        result, _ = run_session(one_function(), ("T", "X"))
        cancels = frames(result, "PAYLOAD_OPERATION_CANCEL")
        self.assertEqual(len(cancels), 1)
        self.assertEqual((cancels[0].payload_id, cancels[0].function_id),
                         (12, 1))

    def test_a_cancel_names_the_run_it_stops(self):
        result, _ = run_session(one_function(), ("T", "X"))
        request = frames(result, "PAYLOAD_OPERATION_REQUEST")[0]
        cancel = frames(result, "PAYLOAD_OPERATION_CANCEL")[0]
        self.assertEqual((cancel.session_id, cancel.request_id),
                         (request.session_id, request.request_id))

    def test_a_cancel_with_no_run_says_so_and_sends_nothing(self):
        result, out = run_session(one_function(), ("X",))
        self.assertEqual(frames(result, "PAYLOAD_OPERATION_CANCEL"), [])
        self.assertIn("no request running", out)


if __name__ == "__main__":
    unittest.main()
