"""A refusal on screen carries its reason and reads differently depending
on who owes it. The panel takes this over from the printed lines: the
last-exchange region names the stage, the result and the owner, while the
printed-refusal suites stay green through the session seam unchanged.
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
OPERATOR_CAUSED = "caused by this Client"
DEVICE_OWED = "owed by the device"


def step_times(inbound, startup=4, step=STEP):
    times = []
    for index, _chunk in enumerate(inbound):
        if index < startup:
            times.append(0)
        else:
            times.append(inbound[startup:index].count(None) * step)
    return times


def refused_panel(stage, result, **fields):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None, None,
               from_device(operation_status(stage=stage, result=result,
                                            **fields)), None]
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, step_times(inbound), clock),
                    keys=("T", session.WAIT, session.WAIT), clock=clock,
                    out=io.StringIO(), run_dir=run_dir, interface=panels)
    first, last = panels.region_rows("last exchange")
    return "\n".join(terminal.rows()[first:last + 1])


class RefusalOnScreen(unittest.TestCase):
    def test_an_inhibit_refusal_shows_its_reason_and_who_owes_it(self):
        text = refused_panel(mav.PAYLOAD_OPERATION_STAGE_REJECTED,
                             mav.PAYLOAD_OPERATION_RESULT_INHIBITED)
        self.assertIn("REJECTED INHIBITED", text)
        self.assertIn(DEVICE_OWED, text)
        self.assertNotIn(OPERATOR_CAUSED, text)

    def test_a_stale_instance_refusal_reads_as_the_clients_own(self):
        text = refused_panel(
            mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE,
            requested_instance_epoch=0, current_instance_epoch=5)
        self.assertIn("REJECTED STALE_INSTANCE", text)
        self.assertIn(OPERATOR_CAUSED, text)
        self.assertNotIn(DEVICE_OWED, text)

    def test_a_failed_run_shows_the_fault_as_the_devices(self):
        text = refused_panel(mav.PAYLOAD_OPERATION_STAGE_FAILED,
                             mav.PAYLOAD_OPERATION_RESULT_FAULT)
        self.assertIn("FAILED FAULT", text)
        self.assertIn(DEVICE_OWED, text)

    def test_a_clean_completion_is_not_read_as_a_refusal(self):
        text = refused_panel(mav.PAYLOAD_OPERATION_STAGE_COMPLETED,
                             mav.PAYLOAD_OPERATION_RESULT_SUCCESS)
        self.assertIn("latest stage COMPLETED SUCCESS", text)
        self.assertNotIn("refusal", text)


if __name__ == "__main__":
    unittest.main()
