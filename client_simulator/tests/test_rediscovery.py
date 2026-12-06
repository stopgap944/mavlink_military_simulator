"""Re-discovery: the catalogue is rebuilt from the wire when the device
changes under the Client. It runs on its own when a Payload the catalogue
never saw answers and when an Instance epoch moves, and the `d` key rebuilds
it after a different payload has been plugged in. What answers replaces what
was there, so a swapped payload does not leave its rows on the screen, and a
trigger fires once rather than on every report that keeps arriving.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.keymap import legend as key_legend
from bench_client.transport import FakeLink
from wiretest import decode, from_device, heartbeat, payload_info, \
    payload_state

STARTUP = [from_device(heartbeat()), None,
           from_device(payload_info(payload_id=12, function_id=1,
                                    function_label=b"release")),
           None]


def discovery_run(inbound, keys):
    link = FakeLink(list(inbound))
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=out, run_dir=run_dir)
        with open(os.path.join(run_dir, "metrics.jsonl")) as fh:
            metrics = [json.loads(line) for line in fh]
    return result, out.getvalue(), metrics


def info_requests(sent):
    """Every PAYLOAD_INFO wildcard request on the wire, startup included."""
    return [msg for msg in decode(sent)
            if msg.get_type() == "COMMAND_LONG"
            and msg.command == mav.MAV_CMD_REQUEST_MESSAGE
            and int(msg.param1) == mav.MAVLINK_MSG_ID_PAYLOAD_INFO]


def rediscovery_rows(metrics):
    return [row for row in metrics if row.get("metric") == "re-discovery"]


class ManualRediscovery(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = discovery_run(
            STARTUP + [None,
                       from_device(payload_info(
                           payload_id=11, function_id=1,
                           payload_label=b"bomb",
                           function_label=b"command-detonate")),
                       None],
            ("d", session.WAIT))

    def test_the_key_asks_the_discovery_chain_again(self):
        self.assertEqual(len(info_requests(self.result.sent)), 2)

    def test_the_key_names_what_it_is_about(self):
        self.assertIn("re-discovery", self.out)

    def test_the_rows_that_answered_replace_the_rows_that_were_there(self):
        self.assertEqual(list(self.result.catalogue.rows), [(11, 1)])

    def test_the_rebuilt_table_prints_the_new_display_label(self):
        tail = self.out.rsplit("re-discovery", 1)[-1]
        self.assertIn("command-detonate", tail)
        self.assertNotIn("dropper/release", tail)

    def test_the_rebuild_is_recorded_with_its_cause_and_rung(self):
        rows = rediscovery_rows(self.metrics)
        self.assertEqual(len(rows), 1)
        self.assertEqual((rows[0]["cause"], rows[0]["rung"],
                          rows[0]["function_count"]), ("key", 1, 1))

    def test_the_key_is_in_the_legend(self):
        self.assertIn("d", key_legend())


class RediscoveryOnAnUnseenPayload(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = discovery_run(
            STARTUP + [None,
                       from_device(payload_state(11, 1)), None,
                       from_device(payload_info(payload_id=11,
                                                function_id=1,
                                                payload_label=b"bomb",
                                                function_label=b"proximity")),
                       None],
            (session.WAIT, session.WAIT, session.WAIT))

    def test_an_unseen_payload_answering_asks_again_on_its_own(self):
        self.assertEqual(len(info_requests(self.result.sent)), 2)
        self.assertIn("payload 11", self.out)

    def test_the_cause_is_recorded(self):
        rows = rediscovery_rows(self.metrics)
        self.assertEqual([row["cause"] for row in rows], ["unseen-payload"])

    def test_the_unseen_payload_ends_up_in_the_table(self):
        self.assertIn((11, 1), self.result.catalogue.rows)


class RediscoveryOnAnInstanceEpochMove(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = discovery_run(
            STARTUP + [None, from_device(payload_state(12, 1,
                                                       instance_epoch=2)),
                       None,
                       from_device(payload_info(payload_id=12, function_id=1,
                                                instance_epoch=2,
                                                function_label=b"release")),
                       None],
            (session.WAIT, session.WAIT, session.WAIT))

    def test_a_moved_instance_epoch_asks_again_on_its_own(self):
        self.assertEqual(len(info_requests(self.result.sent)), 2)
        self.assertIn("epoch", self.out)

    def test_the_cause_is_recorded(self):
        rows = rediscovery_rows(self.metrics)
        self.assertEqual([row["cause"] for row in rows], ["instance-epoch"])

    def test_the_row_carries_the_epoch_that_arrived(self):
        self.assertEqual(
            self.result.catalogue.rows[(12, 1)].instance_epoch, 2)


class OneTriggerIsNotARetryLoop(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.metrics = discovery_run(
            STARTUP + [None, from_device(payload_state(11, 1)), None, None,
                       from_device(payload_state(11, 1, report_sequence=2)),
                       None],
            (session.WAIT, session.WAIT, session.WAIT))

    def test_the_same_unseen_payload_asks_once(self):
        self.assertEqual(len(info_requests(self.result.sent)), 2)

    def test_the_repeated_reports_of_the_new_payload_do_not_re_trigger(self):
        self.assertEqual(len(rediscovery_rows(self.metrics)), 1)


if __name__ == "__main__":
    unittest.main()
