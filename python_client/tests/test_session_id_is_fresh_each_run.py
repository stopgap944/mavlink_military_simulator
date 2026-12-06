"""The session id must be one the requester has not used before.

military.xml says so outright: after every restart the requester takes a value
it has not used before under its own sys/comp identity, from a source that
differs between starts, and 0 is invalid. A fixed session id makes a second
drive against a device that is still recording the first answer `UNKNOWN` +
`DUPLICATE`, and a recorded repeat executes nothing - which is what the bench
showed on the second drive of one boot.

The draw belongs to the command line, not the session seam: a test hands the
seam the id its fake statuses carry.
"""
import io
import os
import tempfile
import unittest

from bench_client import client_sim
from bench_client import operations as ops
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import decode, from_device, heartbeat, payload_info


def main_requests(script_text):
    link = FakeLink([from_device(heartbeat()), None,
                     from_device(payload_info(payload_id=12, function_id=1,
                                              instance_epoch=7,
                                              function_label=b"release")),
                     None])
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        keys = os.path.join(run_dir, "keys.txt")
        with open(keys, "w") as handle:
            handle.write(script_text)
        client_sim.main(["--script", keys, "--run-dir",
                         os.path.join(run_dir, "records")],
                        out=out, link=link)
    return [m for m in decode(link.sent)
            if m.get_type() == "PAYLOAD_OPERATION_REQUEST"]


class SessionIdDraw(unittest.TestCase):
    def test_the_draw_never_hands_back_zero(self):
        self.assertNotEqual(ops.new_session_id(), 0)

    def test_the_draw_does_not_repeat_itself(self):
        drawn = [ops.new_session_id() for _ in range(50)]
        self.assertEqual(len(set(drawn)), 50)


class SessionIdOnTheWire(unittest.TestCase):
    def test_a_run_asked_for_a_fresh_id_sends_one(self):
        link = FakeLink([from_device(heartbeat()), None,
                         from_device(payload_info(
                             payload_id=12, function_id=1, instance_epoch=7,
                             function_label=b"release")),
                         None])
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as run_dir:
            session.run(link=link, keys=("A",), clock=lambda: 0, out=out,
                        run_dir=run_dir, session_id=None)
        requests = [m for m in decode(link.sent)
                    if m.get_type() == "PAYLOAD_OPERATION_REQUEST"]
        self.assertEqual(len(requests), 1)
        self.assertNotEqual(requests[0].session_id, 0)

    def test_every_request_of_a_run_shares_one_session_id(self):
        requests = main_requests("1\nA\nwait\nT\n")
        self.assertEqual(len(requests), 2)
        self.assertEqual(requests[0].session_id, requests[1].session_id)

    def test_two_runs_of_the_tool_do_not_reuse_the_session_id(self):
        first = main_requests("1\nA\n")
        second = main_requests("1\nA\n")
        self.assertNotEqual(first[0].session_id, second[0].session_id)


if __name__ == "__main__":
    unittest.main()
