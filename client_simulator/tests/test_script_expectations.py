"""A key script with inline expectations: a step reads like the flow it
drives, and the first unmet expectation stops the run with a non-zero status
instead of hiding in a log.
"""
import io
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import script
from bench_client.transport import FakeLink
from wiretest import (decode, from_device, heartbeat, operation_status,
                      payload_info)


def discovery():
    return [from_device(heartbeat()), None,
            from_device(payload_info(payload_id=12, function_id=1,
                                     function_label=b"release")),
            None]


def status(stage, result=None):
    return [from_device(operation_status(
        stage=stage, result=mav.PAYLOAD_OPERATION_RESULT_UNKNOWN
        if result is None else result,
        operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None]


def script_run(lines, inbound):
    link = FakeLink(inbound)
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = script.run(link=link, lines=lines, clock=lambda: 0,
                            out=out, run_dir=run_dir)
    return result, out.getvalue()


def kinds(result):
    return [m.get_type() for m in decode(result.sent)]


class ScriptPassing(unittest.TestCase):
    def setUp(self):
        self.lines = [
            "# a digit selects, and sends nothing",
            "T expect sent=ACTIVATE ack=ACCEPTED",
            "wait expect stage=EXECUTING",
            "expect stage=COMPLETED result=SUCCESS",
            "q",
        ]
        self.result, self.out = script_run(
            self.lines,
            discovery()
            + status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED)
            + status(mav.PAYLOAD_OPERATION_STAGE_EXECUTING)
            + status(mav.PAYLOAD_OPERATION_STAGE_COMPLETED,
                     mav.PAYLOAD_OPERATION_RESULT_SUCCESS))

    def test_a_script_that_holds_exits_zero(self):
        self.assertEqual(self.result.exit_status, 0)

    def test_a_wait_step_presses_no_key(self):
        self.assertEqual(kinds(self.result).count("PAYLOAD_OPERATION_REQUEST"),
                         1)

    def test_the_run_drove_the_operation_it_announced(self):
        self.assertIn("send ACTIVATE", self.out)


class ScriptFailing(unittest.TestCase):
    def test_an_unmet_expectation_exits_non_zero(self):
        result, _ = script_run(
            ["T expect ack=EXECUTING"],
            discovery() + status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED))
        self.assertNotEqual(result.exit_status, 0)

    def test_the_run_stops_at_the_first_unmet_expectation(self):
        result, _ = script_run(
            ["T expect ack=REJECTED", "X expect cancelled"],
            discovery() + status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED)
            + status(mav.PAYLOAD_OPERATION_STAGE_CANCELLED,
                     mav.PAYLOAD_OPERATION_RESULT_CANCELLED))
        self.assertNotIn("PAYLOAD_OPERATION_CANCEL", kinds(result))

    def test_the_failure_names_the_step_and_the_expectation(self):
        _, out = script_run(
            ["T expect ack=REJECTED"],
            discovery() + status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED))
        self.assertIn("step 1", out)
        self.assertIn("ack=REJECTED", out)
        self.assertIn("ACCEPTED", out)

    def test_an_acknowledgement_expectation_is_not_met_by_a_stage_report(self):
        result, _ = script_run(
            ["T expect ack=EXECUTING", "wait expect stage=EXECUTING"],
            discovery()
            + status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED)
            + status(mav.PAYLOAD_OPERATION_STAGE_EXECUTING))
        self.assertNotEqual(result.exit_status, 0)

    def test_a_refusal_expectation_names_who_owes_it(self):
        result, _ = script_run(
            ["T expect refusal=device"],
            discovery() + status(
                mav.PAYLOAD_OPERATION_STAGE_REJECTED,
                mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE))
        self.assertNotEqual(result.exit_status, 0)
        result, _ = script_run(
            ["T expect refusal=client"],
            discovery() + status(
                mav.PAYLOAD_OPERATION_STAGE_REJECTED,
                mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE))
        self.assertEqual(result.exit_status, 0)

    def test_a_quiet_expectation_fails_when_the_device_answers(self):
        result, _ = script_run(
            ["T expect quiet"],
            discovery() + status(mav.PAYLOAD_OPERATION_STAGE_ACCEPTED))
        self.assertNotEqual(result.exit_status, 0)

    def test_a_quiet_expectation_holds_when_the_device_is_silent(self):
        result, _ = script_run(["T expect quiet"], discovery())
        self.assertEqual(result.exit_status, 0)


if __name__ == "__main__":
    unittest.main()
