"""The three-rung discovery ladder and what each rung records."""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.transport import FakeLink
from wiretest import (command_ack, heartbeat, from_device, payload_info,
                      payload_state)


def run_session(inbound):
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=(), clock=lambda: 0,
                             out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return result, out.getvalue(), metrics


def discovery_metric(metrics):
    rows = [m for m in metrics if m.get("metric") == "discovery"]
    assert len(rows) == 1, metrics
    return rows[0]


class RungOneWildcardAnswered(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = run_session([
            from_device(heartbeat()), None,
            from_device(payload_info(function_label=b"release")),
            from_device(payload_info(function_id=2,
                                     function_label=b"marker-light")),
            from_device(payload_info(function_id=3, function_type=500,
                                     function_label=b"grapple")),
        ])

    def test_the_wildcard_answer_lands_rung_one(self):
        self.assertEqual(discovery_metric(self.metrics)["rung"], 1)

    def test_the_catalogue_prints_under_display_labels(self):
        self.assertIn("release", self.out)
        self.assertIn("marker-light", self.out)
        self.assertIn("grapple", self.out)

    def test_rung_one_rows_are_advertised(self):
        rows = list(self.result.catalogue.rows.values())
        self.assertEqual(len(rows), 3)
        self.assertTrue(all(row.advertised for row in rows))


class RungTwoUnsolicited(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = run_session([
            from_device(heartbeat()),
            from_device(payload_info(function_label=b"release")),
            None,
            from_device(command_ack(512, 3)),
        ])

    def test_info_arriving_unsolicited_lands_rung_two(self):
        self.assertEqual(discovery_metric(self.metrics)["rung"], 2)
        self.assertIn("unsolicited", self.out)


class RungThreeObserved(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = run_session([
            from_device(heartbeat()),
            from_device(payload_state(12, 1)),
            from_device(payload_state(12, 2)),
            None,
        ])

    def test_state_pairs_alone_land_rung_three(self):
        self.assertEqual(discovery_metric(self.metrics)["rung"], 3)

    def test_rung_three_rows_read_observed_not_advertised(self):
        self.assertIn("observed, not advertised", self.out)
        rows = list(self.result.catalogue.rows.values())
        self.assertEqual(len(rows), 2)
        self.assertFalse(any(row.advertised for row in rows))

    def test_rung_three_rows_show_renewal_duty_as_unknown(self):
        self.assertIn("renewal duty unknown", self.out)

    def test_rung_three_keeps_every_key_pressable(self):
        # Without PAYLOAD_INFO there is no capability_flags to gate keys on,
        # so interop keeps every operation pressable on every row.
        for row in self.result.catalogue.rows.values():
            self.assertTrue(row.pressable)


if __name__ == "__main__":
    unittest.main()
