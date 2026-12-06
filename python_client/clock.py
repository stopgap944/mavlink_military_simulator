"""The host clock, injected so offset, round-trip bound, cadence and jitter
are asserted against known values instead of being measured. The offset math
arrives with the clock ticket.
"""
import time


def realtime_usec():
    return int(time.time() * 1e6)


class SteppedClock:
    """A test clock that advances a fixed step on every call."""

    def __init__(self, start=0, step=1000):
        self.value = start
        self.step = step

    def __call__(self):
        now = self.value
        self.value += self.step
        return now
