"""The census at exit: every message kind the Bench link delivered, counted,
with a kind this build cannot decode listed by its message id number, beside
the run summary a run prints whether it was driven by hand or by script.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.transport import FakeLink
from wiretest import from_device, heartbeat, payload_info, unknown_frame

HEADER = "message kinds seen (count):"


def census_run(inbound):
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=FakeLink(inbound), keys=(session.WAIT,),
                    clock=lambda: 0, out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return out.getvalue(), metrics


def census_rows(out):
    """The census block as label -> count."""
    lines = out.splitlines()
    start = lines.index(HEADER) + 1
    rows = {}
    for line in lines[start:]:
        if not line.startswith("  "):
            break
        label, _spacer, count = line.strip().rpartition("  ")
        rows[label.strip()] = int(count)
    return rows


def discovery_only():
    return [from_device(heartbeat()), None,
            from_device(payload_info(payload_id=12, function_id=1,
                                     function_label=b"release")),
            from_device(payload_info(payload_id=12, function_id=2,
                                     function_label=b"recorder")),
            None]


class CensusAtExit(unittest.TestCase):
    def setUp(self):
        self.out, self.metrics = census_run(discovery_only())
        self.rows = census_rows(self.out)

    def test_every_kind_that_arrived_is_counted(self):
        self.assertEqual(self.rows.get("HEARTBEAT"), 1)
        self.assertEqual(self.rows.get("PAYLOAD_INFO"), 2)

    def test_the_census_counts_the_link_not_this_client(self):
        # The burst asks eight TIMESYNC requests and gets no answer, so no
        # TIMESYNC was seen on the inbound link.
        self.assertNotIn("TIMESYNC", self.rows)

    def test_the_census_rides_in_the_metrics_not_the_raw_record(self):
        census = [row for row in self.metrics if row.get("metric") == "census"]
        self.assertEqual({row["kind"]: row["count"] for row in census},
                         {"HEARTBEAT": 1, "PAYLOAD_INFO": 2})

    def test_the_run_summary_is_printed_at_exit(self):
        self.assertIn("run summary:", self.out)


class AnUndecodableFrame(unittest.TestCase):
    def setUp(self):
        self.out, _ = census_run(discovery_only()
                                 + [unknown_frame(3), unknown_frame(3),
                                    unknown_frame(17)])
        self.rows = census_rows(self.out)

    def test_an_unknown_id_is_listed_by_number(self):
        self.assertEqual(self.rows.get("UNKNOWN id 3"), 2)
        self.assertEqual(self.rows.get("UNKNOWN id 17"), 1)

    def test_an_unknown_id_does_not_stop_the_run(self):
        self.assertIn("discovery rung 1", self.out)


class ALinkThatNeverAnswered(unittest.TestCase):
    def setUp(self):
        self.out, _ = census_run([])

    def test_a_census_of_nothing_says_so(self):
        self.assertEqual(census_rows(self.out), {})
        self.assertIn("nothing arrived on the Bench link", self.out)


if __name__ == "__main__":
    unittest.main()
