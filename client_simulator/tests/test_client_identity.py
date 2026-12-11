"""The one identity the tool puts on the wire, for queries, Stream rules and
operations alike.

Neither half of the requester key may be 0. The interface control document,
step 3, says a requester key carrying a 0 in `requester_system_id`,
`requester_component_id` or `session_id` gets no status at all and is not even
recorded, so a Client that cannot name itself is answered with a silence that
reads exactly like a lost request. `MAV_COMP_ID_AUTOPILOT1` is what the stub
this tool replaced greeted on, standing in for the flight computer.
"""
import io
import tempfile
import unittest

from bench_client import client_sim
from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import from_device, heartbeat, payload_info


_NOWHERE = tempfile.mkdtemp()


def decode(frames):
    parser = mav.MAVLink(None, srcSystem=1, srcComponent=0)
    parser.robust_parsing = True
    decoded = []
    for frame in frames:
        decoded.extend(parser.parse_buffer(bytes(frame)) or [])
    return decoded


class ClientIdentity(unittest.TestCase):
    def setUp(self):
        link = FakeLink([from_device(heartbeat()), None,
                         from_device(payload_info(payload_id=12, function_id=1,
                                                  function_label=b"release")),
                         None])
        with tempfile.TemporaryDirectory() as run_dir:
            self.result = session.run(link=link, keys=("1", "A"),
                                      clock=lambda: 0, out=io.StringIO(),
                                      run_dir=run_dir)
        self.requests = [msg for msg in decode(self.result.sent)
                         if msg.get_type() == "PAYLOAD_OPERATION_REQUEST"]

    def test_the_default_component_stands_for_the_flight_computer(self):
        self.assertEqual(session.DEFAULT_COMP_ID, mav.MAV_COMP_ID_AUTOPILOT1)

    def test_a_lifecycle_request_names_a_requester_it_can_be_answered_as(self):
        self.assertEqual(len(self.requests), 1)
        self.assertEqual(self.requests[0].requester_system_id, 1)
        self.assertEqual(self.requests[0].requester_component_id,
                         mav.MAV_COMP_ID_AUTOPILOT1)


class NullIdentityRejected(unittest.TestCase):
    """The command line will not start a run whose own key answers nothing."""

    def test_a_zero_component_is_refused_before_the_link_is_run(self):
        out = io.StringIO()
        status = client_sim.main(["--comp", "0", "--run-dir", _NOWHERE],
                                 out=out, link=FakeLink([]))
        self.assertEqual(status, 1)
        self.assertIn("requester", out.getvalue())

    def test_a_zero_system_is_refused_before_the_link_is_run(self):
        out = io.StringIO()
        status = client_sim.main(["--sys", "0", "--run-dir", _NOWHERE],
                                 out=out, link=FakeLink([]))
        self.assertEqual(status, 1)
        self.assertIn("requester", out.getvalue())


if __name__ == "__main__":
    unittest.main()
