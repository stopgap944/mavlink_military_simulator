"""A cancel is answered under the cancelled run's correlation key, so the
answer extends the original exchange: the cancellation stages read as the
operation they cancel, on the request they cancel, and not as a new
exchange of their own.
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


def panel_run(inbound, keys):
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(
            link=ScheduledLink(inbound, step_times(inbound), clock),
            keys=keys, clock=clock, out=io.StringIO(), run_dir=run_dir,
            interface=panels)
    return panels, terminal, result


def log_lines(panels, terminal):
    first, last = panels.region_rows("exchange log")
    return [line.strip() for line in terminal.rows()[first + 1:last + 1]
            if line.strip()]


def region_text(panels, terminal, title):
    first, last = panels.region_rows(title)
    return "\n".join(terminal.rows()[first:last + 1])


def cancel_run():
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None, None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None,
               None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_CANCELLING,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_CANCELLED,
                   result=mav.PAYLOAD_OPERATION_RESULT_CANCELLED,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None]
    return panel_run(inbound,
                     ("T", session.WAIT, "X", session.WAIT, session.WAIT))


class CancelExtendsTheExchange(unittest.TestCase):
    def setUp(self):
        self.panels, self.terminal, _ = cancel_run()
        self.lines = log_lines(self.panels, self.terminal)

    def test_the_cancel_goes_into_the_log_naming_the_run_it_cancels(self):
        self.assertIn("send CANCEL payload 12 function 1 request 1",
                      "\n".join(self.lines))

    def test_the_cancellation_stages_extend_the_original_exchange(self):
        self.assertTrue(any(line.startswith("stage report ACTIVATE "
                                            "request 1: CANCELLING")
                            for line in self.lines))
        self.assertTrue(any(line.startswith("stage report ACTIVATE "
                                            "request 1: CANCELLED")
                            for line in self.lines))

    def test_the_cancellation_is_not_logged_as_a_new_exchange(self):
        self.assertFalse(any("CANCEL request" in line
                             for line in self.lines))

    def test_the_last_exchange_still_names_the_cancelled_run(self):
        text = region_text(self.panels, self.terminal, "last exchange")
        self.assertIn("ACTIVATE payload 12 function 1  request 1", text)
        self.assertIn("CANCELLED", text)


if __name__ == "__main__":
    unittest.main()
