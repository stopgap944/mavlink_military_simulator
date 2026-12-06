"""The clock offset from a TIMESYNC exchange, at times the test set rather
than times it measured.

The field convention is the firmware's and the interface control document's,
not the dialect's: the device answers only a request whose tc1 is zero, echoes
the request's ts1 into the reply's tc1, and carries its own clock in
nanoseconds in the reply's ts1. timesync.py writes down the divergence and the
open owner decision in issue #4.
"""
import unittest

from clock import best_estimate, estimate_offset

# The request goes out at one second past on the host clock and is answered
# four milliseconds later. The device clock is five seconds since boot, which
# the firmware carries in nanoseconds.
REQUEST_USEC = 1_000_000
REPLY_USEC = 1_004_000
DEVICE_NSEC = 5_000_000_000


class OneExchange(unittest.TestCase):
    def setUp(self):
        self.estimate = estimate_offset(REQUEST_USEC, REPLY_USEC, DEVICE_NSEC)

    def test_the_offset_is_the_device_clock_against_the_round_trip_midpoint(self):
        # Device 5.000000 s against the host midpoint 1.002000 s.
        self.assertEqual(self.estimate.offset_usec, 3_998_000.0)

    def test_the_bound_is_half_the_round_trip(self):
        self.assertEqual(self.estimate.bound_usec, 2_000.0)

    def test_a_device_timestamp_reads_back_on_the_host_clock(self):
        # Device 5.5 s is host 1.502 s.
        self.assertEqual(self.estimate.device_to_host(5_500_000), 1_502_000.0)

    def test_a_slower_answer_moves_the_midpoint_and_widens_the_bound(self):
        slower = estimate_offset(REQUEST_USEC, REQUEST_USEC + 8_000,
                                 DEVICE_NSEC)
        self.assertEqual(slower.offset_usec, 3_996_000.0)
        self.assertEqual(slower.bound_usec, 4_000.0)


# Three exchanges at times the test set, answered at three different speeds.
# The second is the one to trust: two milliseconds round trip against eight
# and six.
EXCHANGES = (
    (1_000_000, 1_008_000, 5_006_000_000),
    (2_000_000, 2_002_000, 6_000_000_000),
    (3_000_000, 3_006_000, 7_003_000_000),
)


class BestOfSeveralExchanges(unittest.TestCase):
    def setUp(self):
        self.estimate = best_estimate(
            [estimate_offset(*exchange) for exchange in EXCHANGES])

    def test_the_best_estimate_is_the_lowest_round_trip_sample(self):
        self.assertEqual(self.estimate.offset_usec, 3_999_000.0)
        self.assertEqual(self.estimate.bound_usec, 1_000.0)

    def test_the_spread_of_the_round_trips_rides_along(self):
        self.assertEqual(self.estimate.spread_usec, 6_000.0)
        self.assertEqual(self.estimate.samples, 3)

    def test_no_exchanges_is_no_estimate(self):
        self.assertIsNone(best_estimate([]))


if __name__ == "__main__":
    unittest.main()
