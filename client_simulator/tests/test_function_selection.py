"""Digits select only: a digit moves the selection and puts nothing on the
wire, and `p` cycles Payloads when more than one has answered.
"""
import io
import tempfile
import unittest

from bench_client import session
from bench_client.transport import FakeLink
from wiretest import decode, from_device, heartbeat, payload_info


def run_session(inbound, keys):
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    return result, out.getvalue()


def two_functions():
    return [
        from_device(heartbeat()), None,
        from_device(payload_info(payload_id=12, function_id=1,
                                 function_label=b"release")),
        from_device(payload_info(payload_id=12, function_id=2,
                                 function_label=b"marker-light")),
        None,
    ]


def two_payloads():
    return [
        from_device(heartbeat()), None,
        from_device(payload_info(payload_id=12, function_id=1,
                                 payload_label=b"dropper",
                                 function_label=b"release")),
        from_device(payload_info(payload_id=20, function_id=1,
                                 payload_label=b"camera",
                                 function_label=b"shutter")),
        None,
    ]


def operation_requests(result):
    return [m for m in decode(result.sent)
            if m.get_type() == "PAYLOAD_OPERATION_REQUEST"]


class DigitsSelect(unittest.TestCase):
    def test_the_first_row_is_selected_when_discovery_resolves(self):
        _, out = run_session(two_functions(), ())
        self.assertIn("selected payload 12 function 1", out)
        self.assertIn("release", out)

    def test_a_digit_moves_the_selection_and_names_the_row(self):
        _, out = run_session(two_functions(), ("2",))
        self.assertIn("selected payload 12 function 2", out)
        self.assertIn("marker-light", out)

    def test_a_digit_puts_nothing_on_the_wire(self):
        result, _ = run_session(two_functions(), ("1", "2"))
        self.assertEqual(operation_requests(result), [])

    def test_a_digit_off_the_end_of_the_table_selects_nothing(self):
        result, out = run_session(two_functions(), ("7",))
        self.assertIn("no Function 7", out)
        self.assertIn("selected payload 12 function 1", out)
        self.assertEqual(operation_requests(result), [])


class CyclingPayloads(unittest.TestCase):
    def test_p_moves_the_selection_to_the_next_payload(self):
        _, out = run_session(two_payloads(), ("p",))
        self.assertIn("selected payload 20 function 1", out)

    def test_p_wraps_back_to_the_first_payload(self):
        _, out = run_session(two_payloads(), ("p", "p"))
        self.assertIn("selected payload 12 function 1", out)

    def test_p_puts_nothing_on_the_wire(self):
        result, _ = run_session(two_payloads(), ("p", "p"))
        self.assertEqual(operation_requests(result), [])

    def test_p_says_so_when_one_payload_has_answered(self):
        result, out = run_session(two_functions(), ("p",))
        self.assertIn("one Payload answered", out)
        self.assertEqual(operation_requests(result), [])


if __name__ == "__main__":
    unittest.main()
