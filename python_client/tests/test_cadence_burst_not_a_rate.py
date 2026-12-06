"""A batch is not a rate.

Three PAYLOAD_INFO records that arrive inside 140 microseconds of each other
are one emission of three records, not a stream running at fourteen thousand
hertz: the device puts a batch out at once, and dividing a count over the few
microseconds it took to land prints a number no operator can act on.

The line is one device tick. Arrivals spread over at least a tick carry a
delivered rate and a jitter; arrivals inside a shorter span carry their count
and blank rates, which is what a burst looks like when it is read honestly.
"""
import unittest

from bench_client.cadence import Cadence

BURST_USEC = (1_000_000, 1_000_069, 1_000_138)
SPREAD_USEC = (1_000_000, 1_100_000, 1_200_000)


def row_at(times, installed_interval_usec=None):
    cadence = Cadence()
    for when in times:
        cadence.note("PAYLOAD_INFO", when)
    return cadence.row("PAYLOAD_INFO", installed_interval_usec)


class ABatchIsNotARate(unittest.TestCase):
    def test_arrivals_inside_one_tick_report_no_rate(self):
        self.assertIsNone(row_at(BURST_USEC)["delivered_hz"])

    def test_arrivals_inside_one_tick_report_no_jitter(self):
        self.assertIsNone(row_at(BURST_USEC)["jitter_usec"])

    def test_the_batch_is_still_counted(self):
        self.assertEqual(row_at(BURST_USEC)["reports"], 3)

    def test_arrivals_over_a_tick_carry_a_rate(self):
        row = row_at(SPREAD_USEC)
        self.assertAlmostEqual(row["delivered_hz"], 10.0, places=6)
        self.assertEqual(row["jitter_usec"], 0)

    def test_a_batch_under_an_installed_rule_is_still_a_batch(self):
        self.assertIsNone(row_at(BURST_USEC, 20_000)["delivered_hz"])


if __name__ == "__main__":
    unittest.main()
