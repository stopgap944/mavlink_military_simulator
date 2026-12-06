"""Measured cadence and jitter of the reports that actually arrived.

The installed rate is what the Client asked the device for with its Stream
rule. These numbers are what the link delivered, measured on the injected
host clock and printed beside it, so an installed 50 hertz that arrives at
about ten hertz is visible rather than implied.

The delivered rate is the count of arrivals over the span they cover. The
jitter is the largest departure from the average spacing of the same
arrivals: it says whether the schedule is steady or the device is squeezing
it, and it reads against the average rather than against the installed
interval so that a delivered rate short of the installed one stays a rate
disagreement and does not also count as jitter.

A rate needs two arrivals and a jitter needs two spacings. Below that the
reading is unknown, which prints as such instead of as a steady zero.
"""
from collections import namedtuple

from bench_client.latency import HOST_CLOCK

Reading = namedtuple("Reading", ("count", "first_usec", "last_usec",
                                 "delivered_hz", "jitter_usec"))

EMPTY = Reading(count=0, first_usec=None, last_usec=None, delivered_hz=None,
                jitter_usec=None)

# One device tick. Arrivals inside it are one batch of records, not a stream.
TICK_USEC = 100_000


class Cadence:
    """Arrival times per report kind, and what they say about the rate and
    the spacing."""

    def __init__(self):
        self._arrivals = {}

    def note(self, kind, when_usec):
        self._arrivals.setdefault(kind, []).append(when_usec)

    def kinds(self):
        return list(self._arrivals)

    def reading(self, kind):
        """What the arrivals for one report kind say about its rate.

        Arrivals inside a span shorter than one device tick are a batch, not a
        stream: the device puts a batch out at once, so dividing the count over
        the microseconds it took to land prints a rate nobody can act on. Such
        a reading carries its count and blank rates."""
        times = sorted(self._arrivals.get(kind, []))
        if not times:
            return EMPTY
        span = times[-1] - times[0]
        spread = span >= TICK_USEC
        delivered = ((len(times) - 1) * 1e6 / span
                     if spread and len(times) >= 2 and span > 0 else None)
        gaps = [later - earlier for earlier, later in zip(times, times[1:])]
        jitter = None
        if spread and len(gaps) >= 2:
            mean = sum(gaps) / float(len(gaps))
            jitter = max(abs(gap - mean) for gap in gaps)
        return Reading(count=len(times), first_usec=times[0],
                       last_usec=times[-1], delivered_hz=delivered,
                       jitter_usec=jitter)

    def row(self, kind, installed_interval_usec=None):
        """One cadence window as a metrics row: what was installed beside
        what was measured, both on the host clock."""
        reading = self.reading(kind)
        return {
            "metric": "cadence",
            "clock": HOST_CLOCK,
            "kind": kind,
            "installed_interval_usec": installed_interval_usec,
            "installed_hz": (None if installed_interval_usec is None
                             else 1e6 / installed_interval_usec),
            "reports": reading.count,
            "delivered_hz": reading.delivered_hz,
            "jitter_usec": reading.jitter_usec,
            "first_report_host_usec": reading.first_usec,
            "last_report_host_usec": reading.last_usec,
        }
