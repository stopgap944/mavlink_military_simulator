"""A refusal on screen carries its reason and reads differently depending on
who owes it: the Client that sent the request, or the device that judged it.
An ended run - cancelled, preempted, or a recorded duplicate - is an
outcome, and reads as neither.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from bench_client.transport import FakeLink
from wiretest import (RecordingTerminal, from_device, heartbeat,
                      operation_status, payload_info)

OPERATOR_CAUSED = "caused by this Client"
DEVICE_OWED = "owed by the device"


def after_a_press(status, keys=("T",)):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None] + ([from_device(status)] if status is not None else [])
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
    return result, out.getvalue()


class RefusalReading(unittest.TestCase):
    def test_a_refusal_names_the_stage_and_the_result_it_rode(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_INHIBITED))
        self.assertIn("REJECTED", out)
        self.assertIn("INHIBITED", out)

    def test_an_inhibit_refusal_is_the_devices(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_INHIBITED))
        self.assertIn(DEVICE_OWED, out)
        self.assertNotIn(OPERATOR_CAUSED, out)

    def test_a_fault_report_is_the_devices(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_FAILED,
            result=mav.PAYLOAD_OPERATION_RESULT_FAULT))
        self.assertIn(DEVICE_OWED, out)

    def test_a_temporary_rejection_is_the_devices(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_TEMPORARILY_REJECTED))
        self.assertIn(DEVICE_OWED, out)

    def test_a_stale_epoch_refusal_is_the_clients(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE,
            requested_instance_epoch=0, current_instance_epoch=5))
        self.assertIn(OPERATOR_CAUSED, out)
        self.assertNotIn(DEVICE_OWED, out)

    def test_an_impossible_target_refusal_is_the_clients(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_INVALID_TARGET))
        self.assertIn(OPERATOR_CAUSED, out)

    def test_a_wrong_state_refusal_is_the_clients(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_WRONG_STATE))
        self.assertIn(OPERATOR_CAUSED, out)

    def test_a_stale_refusal_names_the_epoch_the_device_is_on(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE,
            requested_instance_epoch=0, current_instance_epoch=5))
        self.assertIn("epoch 5", out)

    def test_an_acknowledgement_is_not_read_as_a_refusal(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED,
            result=mav.PAYLOAD_OPERATION_RESULT_UNKNOWN))
        self.assertNotIn(OPERATOR_CAUSED, out)
        self.assertNotIn(DEVICE_OWED, out)
        self.assertIn("ACCEPTED", out)

    def test_a_status_answering_another_requester_is_left_alone(self):
        _, out = after_a_press(operation_status(
            stage=mav.PAYLOAD_OPERATION_STAGE_REJECTED,
            result=mav.PAYLOAD_OPERATION_RESULT_INHIBITED,
            requester_component_id=9))
        self.assertNotIn("INHIBITED", out)


class AnEndedRunIsNotARefusal(unittest.TestCase):
    """military.xml: stage CANCELLED carries CANCELLED or PREEMPTED, stage
    UNKNOWN carries UNKNOWN or DUPLICATE, and no other stage carries those
    results. A stop that ended a run and a repeat the manager already
    recorded are outcomes, and story 7 is about telling refusals apart -
    none of the three reads as caused by this Client or owed by the
    device."""

    def statuses_out(self, stage, result):
        inbound = [from_device(heartbeat()), None,
                   from_device(payload_info(payload_id=12, function_id=1,
                                            function_label=b"release")),
                   None,
                   from_device(operation_status(
                       stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED)),
                   from_device(operation_status(stage=stage, result=result))]
        link = FakeLink(inbound)
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as run_dir:
            session.run(link=link, keys=("T", session.WAIT),
                        clock=lambda: 0, out=out, run_dir=run_dir)
        return out.getvalue()

    def test_a_cancelled_outcome_reads_as_neither_ones_nor_the_devices(self):
        out = self.statuses_out(mav.PAYLOAD_OPERATION_STAGE_CANCELLED,
                                mav.PAYLOAD_OPERATION_RESULT_CANCELLED)
        self.assertNotIn(OPERATOR_CAUSED, out)
        self.assertNotIn(DEVICE_OWED, out)

    def test_a_preempted_outcome_reads_as_neither_ones_nor_the_devices(self):
        out = self.statuses_out(mav.PAYLOAD_OPERATION_STAGE_CANCELLED,
                                mav.PAYLOAD_OPERATION_RESULT_PREEMPTED)
        self.assertNotIn(OPERATOR_CAUSED, out)
        self.assertNotIn(DEVICE_OWED, out)

    def test_a_duplicate_under_unknown_reads_as_no_refusal(self):
        out = self.statuses_out(mav.PAYLOAD_OPERATION_STAGE_UNKNOWN,
                                mav.PAYLOAD_OPERATION_RESULT_DUPLICATE)
        self.assertNotIn(OPERATOR_CAUSED, out)
        self.assertNotIn(DEVICE_OWED, out)

    def test_a_preempted_run_still_names_its_stage_on_screen(self):
        terminal = RecordingTerminal()
        clock = SteppedClock(start=0, step=0)
        panels = Panels(terminal, clock=clock)
        inbound = [from_device(heartbeat()), None,
                   from_device(payload_info(payload_id=12, function_id=1,
                                            function_label=b"release")),
                   None,
                   from_device(operation_status(
                       stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED)),
                   from_device(operation_status(
                       stage=mav.PAYLOAD_OPERATION_STAGE_CANCELLED,
                       result=mav.PAYLOAD_OPERATION_RESULT_PREEMPTED))]
        with tempfile.TemporaryDirectory() as run_dir:
            session.run(link=FakeLink(inbound), keys=("T", session.WAIT),
                        clock=clock, out=io.StringIO(), run_dir=run_dir,
                        interface=panels)
        text = terminal.text()
        self.assertIn("latest stage CANCELLED PREEMPTED", text)
        self.assertNotIn("refusal owed by the device: CANCELLED", text)


if __name__ == "__main__":
    unittest.main()
