"""The re-estimate: a fixed interval for the rest of the session, one key for a
moment the operator chooses, and the cadence and jitter of both recorded at
times the test set rather than measured off a wall clock.

A later exchange stands on its own instead of joining the burst's best sample:
keeping the sharpest sample forever is how drift gets assumed away.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import keymap
from bench_client import session
from bench_client import timesync
from bench_client.clock import SteppedClock
from wiretest import (ScheduledLink, decode, from_device, heartbeat,
                      payload_info, timesync_reply)

BURST_USEC = 1_000_000
INTERVAL_USEC = timesync.RE_ESTIMATE_INTERVAL_USEC
BURST_ANSWERS = ((1, 8_000, 6_000_000), (2, 2_000, 6_001_000),
                 (3, 6_000, 6_004_000), (4, 4_000, 6_002_000),
                 (5, 3_000, 6_000_500), (6, 7_000, 6_005_000),
                 (7, 2_500, 6_000_750), (8, 5_000, 6_003_000))


def burst_entries():
    """The eight burst answers, each landing at the time the test set, and the
    idle marker that ends that batch."""
    entries = [(timesync_reply(marker, device_usec), BURST_USEC + delay_usec)
               for marker, delay_usec, device_usec in BURST_ANSWERS]
    return entries + [(None, BURST_USEC + 9_000)]


def clock_run(entries, keys=None):
    """A run over link entries at host times the test chose.

    An entry is a (message-or-idle-marker, host_usec) pair: what the link hands
    over next and the host time it hands it over at, None being the idle marker
    that ends a batch. keys defaults to one press per batch, and the greeting
    and discovery batches are already there in front.
    """
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")), None]
    at = [0, 0, 0, BURST_USEC]
    for entry, when in entries:
        inbound.append(None if entry is None else from_device(entry))
        at.append(when)
    keys = [session.WAIT] * sum(1 for entry, _ in entries
                                if entry is None) if keys is None else keys
    clock = SteppedClock(start=0, step=0)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=ScheduledLink(inbound, at, clock),
                             keys=keys, clock=clock, out=out, run_dir=run_dir)
        events = _jsonl(run_dir, "events.jsonl")
        metrics = _jsonl(run_dir, "metrics.jsonl")
    return result, out.getvalue(), metrics, events


def _jsonl(run_dir, name):
    with open(os.path.join(run_dir, name)) as fh:
        return [json.loads(line) for line in fh]


def sent_timesync(result):
    return [msg for msg in decode(result.sent)
            if msg.get_type() == "TIMESYNC"]


def asked_at(event_rows):
    """The host times this Client put a TIMESYNC request on the wire."""
    return [row["t_usec"] for row in event_rows
            if row["dir"] == "tx" and row["msg"] == "TIMESYNC"]


def clock_rows(metrics):
    return [row for row in metrics if row.get("metric") == "clock"]


def cadence_row(metrics):
    rows = [row for row in metrics if row.get("metric") == "clock_cadence"]
    return rows[-1] if rows else None


class FixedInterval(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics, self.events = clock_run(
            burst_entries()
            + [(None, BURST_USEC + INTERVAL_USEC),
               (timesync_reply(9, 16_011_000), BURST_USEC + INTERVAL_USEC
                + 2_000),
               (None, BURST_USEC + INTERVAL_USEC + 2_000),
               (None, BURST_USEC + 2 * INTERVAL_USEC)])

    def test_the_session_asks_again_on_a_fixed_interval(self):
        self.assertEqual(len(sent_timesync(self.result)), 10)

    def test_the_re_estimates_go_out_at_the_times_the_clock_was_set(self):
        self.assertEqual(asked_at(self.events)[8:],
                         [11_000_000, 21_000_000])

    def test_the_cadence_is_recorded_against_the_interval_it_was_asked_to_keep(
            self):
        row = cadence_row(self.metrics)
        self.assertEqual(row["interval_usec"], INTERVAL_USEC)
        self.assertEqual(row["re_estimate_requests"], 2)
        self.assertEqual(row["gaps_usec"], [INTERVAL_USEC, INTERVAL_USEC])
        self.assertEqual(row["jitter_usec"], 0)

    def test_a_re_estimate_is_an_offset_with_a_bound_of_its_own(self):
        row = clock_rows(self.metrics)[-1]
        self.assertEqual(row["samples"], 1)
        self.assertEqual(row["bound_usec"], 1_000.0)

    def test_one_exchange_does_not_print_as_many(self):
        self.assertIn("over 1 exchange (host-side)", self.out)

    def test_a_re_estimate_replaces_the_burst_estimate_so_drift_shows(self):
        # The burst put the device five seconds ahead; this answer says it has
        # gained ten milliseconds since.
        self.assertEqual(clock_rows(self.metrics)[-2]["offset_usec"],
                         5_000_000.0)
        self.assertEqual(clock_rows(self.metrics)[-1]["offset_usec"],
                         5_010_000.0)


class LateStep(unittest.TestCase):
    def test_a_late_step_is_recorded_as_jitter_on_the_interval(self):
        _, _, metrics, events = clock_run(
            burst_entries()
            + [(None, BURST_USEC + INTERVAL_USEC),
               (None, BURST_USEC + 2 * INTERVAL_USEC + 5_000)])
        self.assertEqual(asked_at(events)[8:], [11_000_000, 21_005_000])
        self.assertEqual(cadence_row(metrics)["gaps_usec"],
                         [INTERVAL_USEC, INTERVAL_USEC + 5_000])
        self.assertEqual(cadence_row(metrics)["jitter_usec"], 5_000)


class OperatorKey(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics, self.events = clock_run(
            burst_entries()
            + [(None, 5_000_000), (None, 12_000_000), (None, 15_000_000)],
            keys=[session.WAIT, session.WAIT, "t", session.WAIT])

    def test_the_key_asks_for_the_clock_at_the_moment_the_operator_chose(self):
        self.assertEqual(asked_at(self.events)[8], 5_000_000)
        self.assertIn("send TIMESYNC request marker 9", self.out)

    def test_a_press_moves_the_moment_the_next_interval_is_measured_from(self):
        asked = asked_at(self.events)
        self.assertEqual(len(asked), 10)
        self.assertEqual(asked[9], 15_000_000)

    def test_a_press_is_not_counted_as_jitter(self):
        row = cadence_row(self.metrics)
        self.assertEqual(row["key_requests"], 1)
        self.assertEqual(row["re_estimate_requests"], 1)
        self.assertEqual(row["gaps_usec"], [INTERVAL_USEC])
        self.assertEqual(row["jitter_usec"], 0)


class ClockKey(unittest.TestCase):
    def test_lower_case_t_is_the_clock_key_and_upper_case_t_still_arms(self):
        self.assertEqual(keymap.lookup("t").kind, "timesync")
        self.assertEqual(keymap.lookup("T").kind, "operation")

    def test_the_legend_names_the_clock_key(self):
        self.assertIn("re-request the clock offset", keymap.legend())


if __name__ == "__main__":
    unittest.main()
