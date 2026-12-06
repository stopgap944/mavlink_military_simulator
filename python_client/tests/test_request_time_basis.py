"""The outbound request_time_usec means what its basis says.

A PAYLOAD_OPERATION_REQUEST and a PAYLOAD_OPERATION_CANCEL claim
PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, and the dialect defines that basis
for a request as the payload manager's clock, which "the requester sets
from its TIMESYNC estimate of that clock, less the estimate's
uncertainty". So once the session holds an estimate, the stamp goes out
offset-corrected by it - host plus offset, less the bound - and only a
session still without one sends the raw host value.

Firmware issue #31 (EXPIRED unenforced) means no bench-visible behaviour
changes yet: the manager does not judge the stamp today. The field is
fixed so it means what its basis says the day it does.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.transport import FakeLink
from wiretest import (ScheduledLink, decode, from_device, heartbeat,
                      payload_info, timesync_reply)

# The burst goes out at one second past on the host clock; the answer lands
# two milliseconds later carrying a device clock of 11.001 s. The offset is
# device minus the round-trip midpoint: exactly 10 s, bound 1 ms.
BURST_USEC = 1_000_000
REPLY_USEC = 1_002_000
DEVICE_NSEC = 11_001_000_000
STAMPED_USEC = 11_001_000  # 1.002 s + 10 s - the 1 ms bound


def stamped_run(keys):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None, from_device(timesync_reply(1, DEVICE_NSEC // 1000)),
               None]
    at = [0, 0, BURST_USEC, BURST_USEC, REPLY_USEC, REPLY_USEC]
    clock = SteppedClock(start=0, step=0)
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=ScheduledLink(inbound, at, clock),
                             keys=keys, clock=clock, out=io.StringIO(),
                             run_dir=run_dir)
    return result


def frames(result, kind):
    return [m for m in decode(result.sent) if m.get_type() == kind]


class OnceTheSessionHoldsAnEstimate(unittest.TestCase):
    def setUp(self):
        self.result = stamped_run((session.WAIT, "T", "X"))

    def test_the_operation_is_stamped_on_the_manager_clock(self):
        request = frames(self.result, "PAYLOAD_OPERATION_REQUEST")[0]
        self.assertEqual(request.request_time_usec, STAMPED_USEC)

    def test_the_basis_still_names_the_instance_monotonic_clock(self):
        request = frames(self.result, "PAYLOAD_OPERATION_REQUEST")[0]
        self.assertEqual(request.time_basis,
                         mav.PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC)

    def test_the_cancel_is_stamped_the_same_way(self):
        cancel = frames(self.result, "PAYLOAD_OPERATION_CANCEL")[0]
        self.assertEqual(cancel.request_time_usec, STAMPED_USEC)


class BeforeTheFirstEstimate(unittest.TestCase):
    def test_the_stamp_carries_the_host_value_it_always_did(self):
        inbound = [from_device(heartbeat()), None,
                   from_device(payload_info(payload_id=12, function_id=1,
                                            function_label=b"release")),
                   None]
        with tempfile.TemporaryDirectory() as run_dir:
            result = session.run(link=FakeLink(inbound), keys=("T",),
                                 clock=lambda: 5_000_000, out=io.StringIO(),
                                 run_dir=run_dir)
        request = frames(result, "PAYLOAD_OPERATION_REQUEST")[0]
        self.assertEqual(request.request_time_usec, 5_000_000)


if __name__ == "__main__":
    unittest.main()
