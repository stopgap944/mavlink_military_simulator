"""MAVLink 2 only on the wire out; a frame arriving in the older wire
version is decoded where possible and warned about."""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.transport import FakeLink
from wiretest import command_ack, from_device, heartbeat


def run_session(inbound):
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=(), clock=lambda: 0,
                             out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "events.jsonl")) as fh:
            events = [json.loads(line) for line in fh]
    return result, out.getvalue(), events


class OlderWireVersion(unittest.TestCase):
    def setUp(self):
        # The older wire version carries eight-bit message ids only, so the
        # frames a v1 device can actually put on the wire are the core ones.
        self.result, self.out, self.events = run_session([
            from_device(heartbeat(), v1=True),
            from_device(heartbeat(), v1=True),
            None,
            from_device(command_ack(512, 0), v1=True),
        ])

    def test_v1_frames_are_decoded(self):
        rx = [e for e in self.events if e["dir"] == "rx"]
        self.assertEqual([e["msg"] for e in rx],
                         ["HEARTBEAT", "HEARTBEAT", "COMMAND_ACK"])

    def test_v1_frames_are_warned_about(self):
        warnings = [line for line in self.out.splitlines()
                    if "older wire version" in line]
        self.assertEqual(len(warnings), 2)  # once per kind, not per frame
        self.assertTrue(any("HEARTBEAT" in line for line in warnings))
        self.assertTrue(any("COMMAND_ACK" in line for line in warnings))

    def test_v1_inbound_does_not_push_v1_outbound(self):
        for frame in self.result.sent:
            self.assertEqual(frame[0], 0xFD)


if __name__ == "__main__":
    unittest.main()
