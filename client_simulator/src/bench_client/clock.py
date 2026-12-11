"""The host clock, injected so offset, round-trip bound, cadence and jitter
are asserted against known values instead of being measured, and the offset
math that reads a device timestamp against it.
"""
import time
from collections import namedtuple


def realtime_usec():
    return int(time.time() * 1e6)


class ClockEstimate(namedtuple("ClockEstimate", ("offset_usec", "bound_usec",
                                                 "rtt_usec", "spread_usec",
                                                 "samples"))):
    """An offset with the bound on it, and the round trips it came from."""

    def device_to_host(self, device_usec):
        """One device timestamp read on the host clock, plus or minus the
        bound: the offset is device minus host, so reading a device time
        back subtracts it."""
        return device_usec - self.offset_usec

    def host_to_device(self, host_usec):
        """One host timestamp read on the device clock: the offset is
        device minus host, so stamping a request adds it."""
        return host_usec + self.offset_usec


def estimate_offset(request_usec, reply_usec, device_nsec):
    """One TIMESYNC exchange into an offset with its bound.

    One device timestamp comes back per exchange, so the device took that
    sample somewhere inside the round trip: the midpoint is the best guess at
    when, and half the round trip is the bound on that guess. The answer is an
    offset plus a bound, never a bare offset.

    The offset reads device minus host, so a device timestamp becomes a host
    time by subtracting it.
    """
    rtt_usec = reply_usec - request_usec
    device_usec = device_nsec / 1000.0
    midpoint_usec = request_usec + rtt_usec / 2.0
    return ClockEstimate(offset_usec=device_usec - midpoint_usec,
                         bound_usec=rtt_usec / 2.0, rtt_usec=rtt_usec,
                         spread_usec=0.0, samples=1)


def best_estimate(estimates):
    """The estimate taken from the lowest round-trip sample, carrying the
    spread of the round trips it was picked out of."""
    if not estimates:
        return None
    round_trips = [estimate.rtt_usec for estimate in estimates]
    best = min(estimates, key=lambda estimate: estimate.rtt_usec)
    return ClockEstimate(offset_usec=best.offset_usec,
                         bound_usec=best.bound_usec, rtt_usec=best.rtt_usec,
                         spread_usec=max(round_trips) - min(round_trips),
                         samples=len(estimates))


class SteppedClock:
    """A test clock that advances a fixed step on every call."""

    def __init__(self, start=0, step=1000):
        self.value = start
        self.step = step

    def __call__(self):
        now = self.value
        self.value += self.step
        return now
