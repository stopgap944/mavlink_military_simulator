"""The startup TIMESYNC burst, through the session seam: the frames put on the
wire, the rows recorded, the line printed - no serial port and no terminal.

The reply is read the way the dialect and the interface control document
say: ts1 mirrors the request's marker back unchanged, tc1 carries the
device clock in nanoseconds, and the target names the requester.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.clock import SteppedClock
from wiretest import (DEV_COMP, DEV_SYS, ScheduledLink, decode, from_device,
                      heartbeat, payload_info, timesync_reply,
                      unlabelled_ms_readings)

BURST_USEC = 1_000_000  # the burst goes out one second past, host clock

# Eight answers, each echoing the marker of the request it answers and each
# landing at a time the test set, so exactly one round trip is the fastest.
# The device clock is microseconds here and nanoseconds on the wire. An
# answer may carry a fourth entry, the sys/comp that sent it, for a reply
# from some other component on the link.
ANSWERS = (
    (1, 8_000, 6_000_000),
    (2, 2_000, 6_001_000),
    (3, 6_000, 6_004_000),
    (4, 4_000, 6_002_000),
    (5, 3_000, 6_000_500),
    (6, 7_000, 6_005_000),
    (7, 2_500, 6_000_750),
    (8, 5_000, 6_003_000),
)


def burst_run(answers=ANSWERS, target=None, keys=(session.WAIT,)):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")), None]
    at = [0, 0, 0, BURST_USEC]
    for answer in answers:
        marker, delay_usec, device_usec, source = (answer + (None,))[:4]
        sender = source or (DEV_SYS, DEV_COMP)
        inbound.append(from_device(timesync_reply(marker, device_usec,
                                                 target=target),
                                   sys_id=sender[0], comp_id=sender[1]))
        at.append(BURST_USEC + delay_usec)
    inbound.append(None)
    at.append(BURST_USEC + answers[-1][1])
    clock = SteppedClock(start=0, step=0)
    out = io.StringIO()
    # the prefix pins an "ms" into the printed records path (#104)
    with tempfile.TemporaryDirectory(prefix="ms") as run_dir:
        result = session.run(link=ScheduledLink(inbound, at, clock),
                             keys=keys, clock=clock, out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return result, out.getvalue(), metrics


def sent_timesync(result):
    return [msg for msg in decode(result.sent)
            if msg.get_type() == "TIMESYNC"]


def clock_rows(metrics):
    return [row for row in metrics if row.get("metric") == "clock"]


class BurstOnTheWire(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = burst_run()
        self.requests = sent_timesync(self.result)

    def test_the_startup_burst_puts_eight_timesync_requests_on_the_wire(self):
        self.assertEqual(len(self.requests), 8)

    def test_every_request_asks_rather_than_answers(self):
        self.assertEqual([msg.tc1 for msg in self.requests], [0] * 8)

    def test_every_request_carries_a_marker_for_the_device_to_echo(self):
        self.assertEqual(sorted(msg.ts1 for msg in self.requests),
                         [1, 2, 3, 4, 5, 6, 7, 8])

    def test_a_request_names_the_manager_that_answers(self):
        self.assertEqual({(msg.target_system, msg.target_component)
                          for msg in self.requests}, {(2, 190)})

    def test_the_burst_says_what_it_is_about_to_send(self):
        self.assertIn("sending 8 TIMESYNC requests", self.out)


class AnswerReadTheFirmwaresWay(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = burst_run()
        self.row = clock_rows(self.metrics)[-1]

    def test_the_offset_comes_from_the_lowest_round_trip_sample(self):
        self.assertEqual(self.row["round_trip_usec"], 2_000.0)
        self.assertEqual(self.row["offset_usec"], 5_000_000.0)

    def test_the_printed_answer_is_an_offset_and_a_bound_never_a_bare_offset(
            self):
        self.assertIn("clock offset +5000.000 ms, bound +/- 1.000 ms",
                      self.out)

    def test_the_spread_of_the_round_trips_is_printed(self):
        self.assertIn("spread 6.000 ms", self.out)

    def test_the_bound_rides_in_the_recorded_row(self):
        self.assertEqual(self.row["bound_usec"], 1_000.0)
        self.assertEqual(self.row["spread_usec"], 6_000.0)

    def test_every_answer_records_the_estimate_it_improves(self):
        self.assertEqual(self.row["samples"], 8)
        self.assertEqual(len(clock_rows(self.metrics)), 8)

    def test_every_printed_number_is_labelled_host_side(self):
        self.assertEqual(unlabelled_ms_readings(self.out), [])


class AnAnswerThatIsNotOurs(unittest.TestCase):
    def test_a_reply_naming_another_requester_is_not_read_as_an_answer(self):
        _, out, metrics = burst_run(answers=((1, 2_000, 6_001_000),),
                                    target=(9, 9))
        self.assertEqual(clock_rows(metrics), [])
        self.assertIn("no TIMESYNC answer came back", out)

    def test_a_frame_that_asks_is_not_read_as_an_answer(self):
        _, out, metrics = burst_run(answers=((0, 2_000, 6_001_000),))
        self.assertEqual(clock_rows(metrics), [])
        self.assertIn("no TIMESYNC answer came back", out)

    def test_an_answer_that_echoes_nothing_asked_is_not_read_as_an_answer(self):
        _, out, metrics = burst_run(answers=((99, 2_000, 6_001_000),))
        self.assertEqual(clock_rows(metrics), [])
        self.assertIn("no TIMESYNC answer came back", out)

    def test_an_answer_from_another_component_is_not_read_as_an_answer(self):
        result, out, metrics = burst_run(
            answers=((1, 2_000, 6_001_000, (3, 17)),))
        self.assertEqual(clock_rows(metrics), [])
        self.assertIn("no TIMESYNC answer came back", out)
        self.assertIn("sys 3 comp 17",
                      result.timesync.rejections[result.timesync.SOURCE])

    def test_a_foreign_answer_on_the_same_marker_leaves_the_probe_open(self):
        # The collision the dialect spec names: another component answers the
        # probe from its own clock with the same mirrored ts1, and the device
        # answering afterwards on that same marker still counts.
        result, _out, metrics = burst_run(
            answers=((1, 2_000, 6_001_000, (3, 17)),
                     (1, 3_000, 6_002_000)))
        row = clock_rows(metrics)[-1]
        self.assertEqual(row["samples"], 1)
        self.assertEqual(row["offset_usec"], 5_000_500.0)
        self.assertIn("sys 3 comp 17",
                      result.timesync.rejections[result.timesync.SOURCE])

    def test_a_foreign_echo_of_a_recycled_marker_does_not_contaminate(self):
        # The recycled-marker sequence (#125): the device answers and its
        # marker resolves, then a foreign responder that keeps echoing
        # mirrored markers reaches the next request's value. Its late echo of
        # the resolved marker is a plain marker reject, not a spurious SOURCE
        # one, and its echo of the outstanding marker is left unaccepted, so
        # the device's own answer on that marker still lands and the estimate
        # stays the device's clock rather than the foreign one.
        result, _out, metrics = burst_run(
            answers=((1, 4_000, 6_001_000),
                     (1, 4_500, 9_999_000, (3, 17)),
                     (2, 5_500, 9_999_500, (3, 17)),
                     (2, 6_000, 6_002_000)))
        rows = clock_rows(metrics)
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[-1]["round_trip_usec"], 4_000.0)
        self.assertEqual(rows[-1]["offset_usec"], 4_999_000.0)
        # The two counted round trips are the device's own 4.0 ms and 6.0 ms,
        # not the foreign echo's 5.5 ms.
        self.assertEqual(rows[-1]["spread_usec"], 2_000.0)
        # The first SOURCE rejection names ts1 2, the outstanding marker -
        # the late echo of resolved marker 1 was rejected as a marker.
        self.assertIn("ts1 2",
                      result.timesync.rejections[result.timesync.SOURCE])


if __name__ == "__main__":
    unittest.main()
