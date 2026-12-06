"""The record: one directory per run stamped at start, raw events with frame
hex, and the computed numbers in a separate file so re-interpreting a metric
never invalidates the capture.
"""
import io
import json
import os
import shutil
import tempfile
import unittest

from bench_client import recording, session
from bench_client.transport import FakeLink
from wiretest import from_device, heartbeat, payload_info

# 2026-01-02T03:04:05Z
STAMP_USEC = 1767323045000000


def read_jsonl(path):
    with open(path) as fh:
        return [json.loads(line) for line in fh]


class RunDirectory(unittest.TestCase):
    def test_the_run_directory_is_stamped_at_start(self):
        previous = os.getcwd()
        with tempfile.TemporaryDirectory() as tmp:
            os.chdir(tmp)
            try:
                try:
                    result = session.run(link=FakeLink([]), keys=(),
                                         clock=lambda: STAMP_USEC,
                                         out=io.StringIO())
                    self.assertEqual(
                        result.run_dir,
                        os.path.join(recording.evidence_root(),
                                     "2026-01-02T03-04-05Z"))
                    self.assertTrue(os.path.isdir(result.run_dir))
                finally:
                    shutil.rmtree(result.run_dir, ignore_errors=True)
            finally:
                os.chdir(previous)


class EventRecord(unittest.TestCase):
    def setUp(self):
        self.link = FakeLink([
            from_device(heartbeat()),
            from_device(payload_info(function_label=b"release")),
        ])
        self.tmp = tempfile.TemporaryDirectory()
        self.result = session.run(link=self.link, keys=(),
                                  clock=lambda: STAMP_USEC,
                                  out=io.StringIO(),
                                  run_dir=self.tmp.name)
        self.events = read_jsonl(os.path.join(self.tmp.name, "events.jsonl"))

    def tearDown(self):
        self.tmp.cleanup()

    def test_every_frame_on_the_link_is_recorded_with_its_raw_hex(self):
        directions = [e["dir"] for e in self.events]
        self.assertEqual(directions[0], "tx")  # the greeting beat
        kinds = [(e["dir"], e["msg"]) for e in self.events]
        self.assertIn(("tx", "HEARTBEAT"), kinds)
        self.assertIn(("rx", "HEARTBEAT"), kinds)
        self.assertIn(("rx", "PAYLOAD_INFO"), kinds)
        for e in self.events:
            self.assertRegex(e["hex"], r"^(fd|fe)[0-9a-f]+$")

    def test_rows_carry_the_host_microsecond_stamp(self):
        for e in self.events:
            self.assertEqual(e["t_usec"], STAMP_USEC)

    def test_decoded_fields_that_matter_ride_along(self):
        info = [e for e in self.events if e["msg"] == "PAYLOAD_INFO"][0]
        self.assertEqual(str(info["fields"]["function_label"]), "release")

    def test_metrics_are_a_separate_file(self):
        metrics = read_jsonl(os.path.join(self.tmp.name, "metrics.jsonl"))
        self.assertTrue(all("hex" not in row for row in metrics))
        self.assertTrue(any(row.get("metric") == "discovery"
                            for row in metrics))
        self.assertTrue(all("metric" not in row for row in self.events))


if __name__ == "__main__":
    unittest.main()
