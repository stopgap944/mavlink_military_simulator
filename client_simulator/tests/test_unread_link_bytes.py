"""Bytes the parser cannot read on the Bench link: one garbled frame does not
abort the run, the refused bytes stay in the raw record for a later re-decode,
and the count is printed at exit.

The live Bench link delivers these - a CDC backlog or a torn frame puts bytes
on the wire that are not a frame. A run held open for an operator cannot end
because of one of them.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.transport import FakeLink
from wiretest import from_device, heartbeat, payload_info

GARBAGE = b"\x15\x00\x00"


def unread_run():
    out = io.StringIO()
    inbound = [from_device(heartbeat()), None,
               GARBAGE,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None]
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=FakeLink(inbound), keys=(session.WAIT,),
                    clock=lambda: 0, out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
        with open(os.path.join(run_dir, "events.jsonl")) as fh:
            events = [json.loads(line) for line in fh]
    return out.getvalue(), metrics, events


class UnreadLinkBytes(unittest.TestCase):
    def setUp(self):
        self.out, self.metrics, self.events = unread_run()

    def test_the_run_survives_bytes_it_cannot_read(self):
        self.assertIn("dropper/release", self.out)

    def test_the_refused_bytes_are_counted_at_exit(self):
        line = [text for text in self.out.splitlines()
                if text.startswith("unread bytes:")]
        self.assertEqual(len(line), 1, self.out)
        self.assertIn(str(len(GARBAGE)), line[0])

    def test_the_refusal_says_what_could_not_be_read(self):
        self.assertIn("warning: unread bytes", self.out)

    def test_the_refused_bytes_stay_in_the_raw_record(self):
        rows = [row for row in self.events if row["msg"] == "UNREAD"]
        self.assertEqual([row["hex"] for row in rows], [GARBAGE.hex()])

    def test_the_count_is_a_computed_row_not_a_raw_one(self):
        rows = [row for row in self.metrics if row.get("metric") == "unread_bytes"]
        self.assertEqual([row["bytes"] for row in rows], [len(GARBAGE)])


if __name__ == "__main__":
    unittest.main()
