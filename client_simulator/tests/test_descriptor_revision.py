"""descriptor_revision reads as unknown when it is zero, and the session
holds one value for the whole run so a repeat under one key can never be
refused as a profile mismatch.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.transport import FakeLink
from wiretest import from_device, heartbeat, payload_info


def run_session(inbound):
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=(), clock=lambda: 0,
                             out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return result, out.getvalue(), metrics[0]


class DescriptorRevision(unittest.TestCase):
    def test_zero_reads_as_unknown(self):
        _, out, discovery = run_session([
            from_device(heartbeat()), None,
            from_device(payload_info(descriptor_revision=0)),
        ])
        self.assertIsNone(discovery["descriptor_revision"])
        self.assertIn("descriptor=unknown", out)

    def test_the_session_holds_one_value(self):
        _, _, discovery = run_session([
            from_device(heartbeat()), None,
            from_device(payload_info(function_id=1, descriptor_revision=7)),
            from_device(payload_info(function_id=2, descriptor_revision=0)),
        ])
        self.assertEqual(discovery["descriptor_revision"], 7)


if __name__ == "__main__":
    unittest.main()
