"""Zero is invalid as an operation target - both PAYLOAD_OPERATION_REQUEST
and PAYLOAD_OPERATION_CANCEL say so on their target fields - so with no
device sys/comp learned off the Bench link yet the lifecycle press is
held and the operator is told why, rather than a zero target going out
on the wire."""
import io
import tempfile
import unittest

from bench_client import session
from bench_client.transport import FakeLink
from wiretest import decode


def silent_press(keys):
    with tempfile.TemporaryDirectory() as run_dir:
        out = io.StringIO()
        result = session.run(link=FakeLink([]), keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    kinds = [m.get_type() for m in decode(result.sent)]
    return out.getvalue(), kinds


class NoAddressYet(unittest.TestCase):
    def setUp(self):
        self.out, self.kinds = silent_press(("A", "T", "z", "n", "X"))

    def test_no_operation_or_cancel_goes_out_with_a_zero_target(self):
        self.assertNotIn("PAYLOAD_OPERATION_REQUEST", self.kinds)
        self.assertNotIn("PAYLOAD_OPERATION_CANCEL", self.kinds)

    def test_the_hold_names_the_link_as_the_reason(self):
        self.assertIn("held", self.out)
        self.assertIn("Bench link", self.out)


if __name__ == "__main__":
    unittest.main()
