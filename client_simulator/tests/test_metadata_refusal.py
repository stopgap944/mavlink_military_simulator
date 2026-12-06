"""A component metadata refusal is reported as the refusal it is, not
treated as fatal; silence is tolerated too.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.transport import FakeLink
from wiretest import command_ack, from_device, heartbeat, payload_info


def run_session(inbound):
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=(), clock=lambda: 0,
                             out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return result, out.getvalue(), metrics[0]


class MetadataRefusal(unittest.TestCase):
    def test_refusal_is_reported_as_the_refusal_it_is(self):
        _, out, discovery = run_session([
            from_device(heartbeat()), None,
            from_device(command_ack(mav.MAV_CMD_REQUEST_MESSAGE,
                                    mav.MAV_RESULT_UNSUPPORTED)),
            from_device(command_ack(mav.MAV_CMD_REQUEST_MESSAGE,
                                    mav.MAV_RESULT_ACCEPTED)),
            from_device(command_ack(mav.MAV_CMD_REQUEST_MESSAGE,
                                    mav.MAV_RESULT_ACCEPTED)),
        ])
        self.assertIn("component metadata", out)
        self.assertIn("refused", out)
        self.assertIn("UNSUPPORTED", out)
        self.assertEqual(discovery["metadata"], "refused")

    def test_refusal_is_not_fatal(self):
        result, out, _ = run_session([
            from_device(heartbeat()), None,
            from_device(command_ack(mav.MAV_CMD_REQUEST_MESSAGE,
                                    mav.MAV_RESULT_UNSUPPORTED)),
            from_device(payload_info(function_label=b"release")),
        ])
        self.assertEqual(result.exit_status, 0)
        self.assertIn("release", out)

    def test_silence_is_tolerated(self):
        result, _, discovery = run_session([from_device(heartbeat()), None])
        self.assertEqual(result.exit_status, 0)
        self.assertEqual(discovery["metadata"], "silent")


if __name__ == "__main__":
    unittest.main()
