"""A PAYLOAD_OPERATION_STATUS this Client cannot match - it names another
requester, or a request this Client never sent - is recorded, and now
reads in the exchange log as what it is: someone else's traffic, not a
refusal of this Client's run.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, from_device,
                      heartbeat, operation_status, payload_info)

STEP = 100_000


def step_times(inbound, startup=4, step=STEP):
    times = []
    for index, _chunk in enumerate(inbound):
        if index < startup:
            times.append(0)
        else:
            times.append(inbound[startup:index].count(None) * step)
    return times


def unmatched_run(status):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None, None, from_device(status), None]
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, step_times(inbound), clock),
                    keys=(session.WAIT, session.WAIT), clock=clock,
                    out=io.StringIO(), run_dir=run_dir, interface=panels)
    first, last = panels.region_rows("exchange log")
    lines = [line.strip() for line in terminal.rows()[first + 1:last + 1]
             if line.strip()]
    exchange_first, exchange_last = panels.region_rows("last exchange")
    exchange = "\n".join(terminal.rows()[exchange_first:exchange_last + 1])
    return lines, exchange


class AnotherRequestersStatus(unittest.TestCase):
    def setUp(self):
        self.lines, self.exchange = unmatched_run(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_INHIBITED,
            requester_component_id=9))

    def test_it_reads_in_the_log_as_an_unmatched_status(self):
        self.assertTrue(any(line.startswith("unmatched status")
                            and "REJECTED INHIBITED" in line
                            and "comp 9" in line
                            for line in self.lines))

    def test_it_is_not_read_as_a_refusal_of_this_runs_exchange(self):
        self.assertFalse(any("refusal" in line for line in self.lines))

    def test_the_last_exchange_still_reads_untouched(self):
        self.assertIn("nothing sent yet", self.exchange)


class ARequestNeverSent(unittest.TestCase):
    def test_a_status_for_a_request_never_sent_reads_in_the_log(self):
        lines, _ = unmatched_run(operation_status(
            request_id=77,
            stage=mav.PAYLOAD_OPERATION_STAGE_EXECUTING))
        self.assertTrue(any(line.startswith("unmatched status")
                            and "request 77" in line and "EXECUTING" in line
                            for line in lines))


if __name__ == "__main__":
    unittest.main()
