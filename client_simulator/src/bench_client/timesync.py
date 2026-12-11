"""TIMESYNC: the startup burst, the fixed-interval re-estimate, and the clock
offset with its bound.

The field convention is the dialect's, as issue #4 decided:

    request   TIMESYNC tc1=0        ts1=<marker>
    reply     TIMESYNC tc1=<device clock, nanoseconds>  ts1=<marker>

so the reply mirrors the request's ts1 back unchanged, carries the device
clock in nanoseconds in its own tc1, and sets target_system and
target_component to the requester it is answering. The firmware, its host
suite and the interface control document all agree on this reading, so this
Client follows them and does not quietly support both readings. Captures
taken before that decision recorded the two fields the other way round.

The marker is the arbitrary one the client guide's exchange shows (0x1234 in
that example): it is only ever read back as an echo, so it counts up instead of
carrying a clock, and one clock tick can carry several requests.

No echo is sent back for an answer. This device answers only a request whose
tc1 is zero and ignores a filled tc1, so an echo would be traffic the Bench
link has no use for.

There is no tc2 in this dialect, so exactly one device timestamp comes back per
exchange and the answer is an offset plus a bound, never a bare offset.

The burst is the window the best sample is picked out of. Each later exchange -
an interval re-estimate or the operator's key - stands on its own with its own
bound, so the printed offset can move and drift shows up instead of being
assumed away by a sample that stopped representing the clock the moment it was
taken.
"""
from bench_client import mavlink_military as mav
from bench_client.clock import best_estimate, estimate_offset
from bench_client.latency import HOST_CLOCK

# The startup burst: about eight requests, the lowest round trip of them the
# one to keep.
BURST_REQUESTS = 8

# The re-estimate interval for the rest of the session, on the host clock. The
# re-estimate rides the session's own steps, so it lands on the first step
# after the interval rather than on a timer of its own.
RE_ESTIMATE_INTERVAL_USEC = 10_000_000


class Timesync:
    """The TIMESYNC exchanges of one session: the requests this Client asks,
    the answers it accepts as its own, and the schedule the re-estimates ride.
    """

    BURST = "burst"
    INTERVAL = "interval"
    KEY = "key"

    # Why a TIMESYNC that arrived was not read as the answer to a request this
    # Client asked: it was asking rather than answering, it echoed a marker
    # never asked, it named some other requester, or it came from a component
    # other than the one the probe was addressed to.
    ASKS = "asks"
    MARKER = "marker"
    TARGET = "target"
    SOURCE = "source"

    def __init__(self, requester, burst=BURST_REQUESTS,
                 interval_usec=RE_ESTIMATE_INTERVAL_USEC):
        self.requester = requester
        self.burst = burst
        self.interval_usec = interval_usec
        self.estimate = None
        self.answers = 0
        self.rejections = {}
        self._samples = []
        self._asked = {}
        self._marker = 0
        self._last_request_usec = None
        self._gaps_usec = []
        self.interval_requests = 0
        self.key_requests = 0

    def _rejected(self, reason, detail):
        """Say why a frame was left unread as an answer, keeping the first
        reading of each kind so a run reports what it saw first."""
        self.rejections.setdefault(reason, detail)
        return False

    def reject_reasons(self):
        """The reasons a reply was not read as an answer, in the order they
        first appeared."""
        return [self.rejections[reason] for reason in self.rejections]

    def request(self, target, now_usec, kind=BURST):
        """One request: tc1 zero asks, ts1 carries the marker the device
        mirrors back unchanged."""
        self._marker += 1
        marker = self._marker
        if kind == self.INTERVAL and self._last_request_usec is not None:
            self._gaps_usec.append(now_usec - self._last_request_usec)
            self.interval_requests += 1
        elif kind == self.KEY:
            self.key_requests += 1
        self._last_request_usec = now_usec
        # The target is kept with the marker because the answer must come from
        # this component, not merely mirror the marker (#125).
        self._asked[marker] = (now_usec, kind, tuple(target))
        return mav.MAVLink_timesync_message(
            ts1=marker, tc1=0, target_system=target[0],
            target_component=target[1])

    def accept(self, msg, now_usec):
        """Read one inbound TIMESYNC, and say whether it answers a request
        this Client asked.

        It answers rather than asks, it names this Client as its requester,
        its ts1 is a marker still outstanding, and it came from the component
        that probe addressed: a reply from the wrong component is rejected by
        source, so a foreign answer mirroring the same ts1 cannot collide
        with the live probe from the probed component. Anything else belongs
        to someone else's exchange and is left in the raw record alone, with
        the reason it was left there kept for the startup run to assert on.
        """
        if msg.tc1 == 0:
            return self._rejected(
                self.ASKS, "a TIMESYNC arrived asking (tc1 zero), not "
                           "answering")
        if msg.ts1 not in self._asked:
            return self._rejected(
                self.MARKER, "the reply echoes ts1 %d, a marker this Client "
                             "never asked" % msg.ts1)
        if (msg.target_system, msg.target_component) != tuple(self.requester):
            return self._rejected(
                self.TARGET, "the reply targets sys %d comp %d, not this "
                             "Client sys %d comp %d"
                             % (msg.target_system, msg.target_component,
                                self.requester[0], self.requester[1]))
        probed = self._asked[msg.ts1][2]
        if (msg.get_srcSystem(), msg.get_srcComponent()) != probed:
            return self._rejected(
                self.SOURCE, "the reply echoes ts1 %d but came from sys %d "
                             "comp %d, not the probed sys %d comp %d"
                             % (msg.ts1, msg.get_srcSystem(),
                                msg.get_srcComponent(), probed[0], probed[1]))
        sent_usec, kind, _probe = self._asked.pop(msg.ts1)
        if kind != self.BURST:
            # A later exchange stands on its own, with its own bound. Holding
            # on to the sharpest sample forever is how drift gets assumed away.
            self._samples = []
        self._samples.append(estimate_offset(sent_usec, now_usec, msg.tc1))
        self.estimate = best_estimate(self._samples)
        self.answers += 1
        return True

    def due(self, now_usec):
        """Whether the fixed interval has run out since the last request - the
        operator's own press included, because a press chosen by hand moves the
        moment the next interval is measured from."""
        if self._last_request_usec is None:
            return True
        return now_usec - self._last_request_usec >= self.interval_usec

    def stamp_request(self, host_usec, stop=False):
        """The outbound (time_basis, request_time_usec) pair for one request
        or cancel.

        The dialect defines the instance-monotonic basis for a request as
        the payload manager's clock, which the requester sets from its
        TIMESYNC estimate of that clock, less the estimate's uncertainty -
        so the stamp is the host time carried over by the offset with the
        bound, grown by the drift allowance since the exchange, taken off.

        With no estimate yet a stop (a generic DISARM or DEACTIVATE) goes
        out on the UNKNOWN basis with request_time_usec 0 - the pair the
        dialect and the protocol's own diagram name for a requester with no
        clock, and what the library spec obliges: "a stop is stamped on the
        UNKNOWN basis". Any other request has nothing to convert by and
        sends the host value as it always did; UNKNOWN is invalid on a
        cancel, and this Client has no trusted UTC to offer instead.

        Firmware issue #31 leaves EXPIRED unenforced on this device, so
        the corrected stamp changes the field, not yet the bench's answer.
        """
        if self.estimate is None:
            if stop:
                return mav.PAYLOAD_TIME_BASIS_UNKNOWN, 0
            return mav.PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, host_usec
        return (mav.PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC,
                int(self.estimate.host_to_device(host_usec)
                    - self.estimate.uncertainty_at(host_usec)))

    def estimate_row(self):
        """The current estimate as a metrics row: offset, bound, and the round
        trips the offset was picked out of."""
        return {
            "metric": "clock",
            "clock": HOST_CLOCK,
            "offset_usec": self.estimate.offset_usec,
            "bound_usec": self.estimate.bound_usec,
            "round_trip_usec": self.estimate.rtt_usec,
            "spread_usec": self.estimate.spread_usec,
            "samples": self.estimate.samples,
        }

    def cadence_row(self):
        """How the re-estimates actually landed, against the interval they were
        asked to keep. A press of the operator's key is not jitter, so it is
        counted separately and only resets the moment the next gap is measured
        from."""
        if not self._gaps_usec:
            return None
        return {
            "metric": "clock_cadence",
            "clock": HOST_CLOCK,
            "interval_usec": self.interval_usec,
            "re_estimate_requests": self.interval_requests,
            "key_requests": self.key_requests,
            "gaps_usec": list(self._gaps_usec),
            "jitter_usec": max(abs(gap - self.interval_usec)
                               for gap in self._gaps_usec),
        }


def describe_estimate(estimate):
    """One estimate the way the operator reads it: offset with its bound, the
    spread beside it, every number host-side."""
    return ("clock offset %+.3f ms, bound +/- %.3f ms, spread %.3f ms over %d "
            "exchange%s (host-side)\n"
            % (estimate.offset_usec / 1000.0, estimate.bound_usec / 1000.0,
               estimate.spread_usec / 1000.0, estimate.samples,
               "" if estimate.samples == 1 else "s"))
