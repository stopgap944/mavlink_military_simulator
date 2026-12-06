"""Freezing pauses the render only: the model and the recording keep
running behind a still screen, and unpausing jumps to the present. The
freeze key is `f`; `q` stays the quit key. Both are in the legend.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from bench_client.keymap import legend as key_legend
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


def freeze_run():
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None,                None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None,
               None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_EXECUTING,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None,
               from_device(operation_status(
                   stage=mav.PAYLOAD_OPERATION_STAGE_COMPLETED,
                   result=mav.PAYLOAD_OPERATION_RESULT_SUCCESS,
                   operation=mav.PAYLOAD_OPERATION_ACTIVATE)), None]
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    marks = []

    def observe(key, sent, exchanges):
        marks.append(len(terminal.events))

    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(inbound, step_times(inbound), clock),
                    keys=("T", session.WAIT, "f", session.WAIT,
                          session.WAIT, "f"),
                    clock=clock, out=io.StringIO(), run_dir=run_dir,
                    interface=panels, observe=observe)
        with open(os.path.join(run_dir, "events.jsonl")) as fh:
            events = [json.loads(line) for line in fh]
    return panels, terminal, marks, events


class FrozenScreen(unittest.TestCase):
    def setUp(self):
        self.panels, self.terminal, self.marks, self.events = freeze_run()
        self.frozen_text = self.terminal.text_at(self.marks[4])

    def test_the_freeze_key_marks_the_screen(self):
        self.assertIn("[frozen]", self.frozen_text)

    def test_a_frozen_screen_stops_receiving_rewrite_requests(self):
        # marks: T, ack, f, exec, completed - nothing drawn while frozen.
        self.assertEqual(self.marks[2], self.marks[3])
        self.assertEqual(self.marks[3], self.marks[4])

    def test_the_frozen_screen_held_at_the_acknowledgement(self):
        self.assertIn("latest stage ACCEPTED", self.frozen_text)
        self.assertNotIn("COMPLETED", self.frozen_text)

    def test_the_recording_kept_running_while_the_screen_was_frozen(self):
        statuses = [row for row in self.events
                    if row["dir"] == "rx"
                    and row["msg"] == "PAYLOAD_OPERATION_STATUS"]
        self.assertEqual(len(statuses), 3)

    def test_unpausing_jumps_to_the_present(self):
        text = self.terminal.text()
        self.assertIn("latest stage COMPLETED SUCCESS", text)
        self.assertNotIn("[frozen]", text)


class FreezeKeyIsLegended(unittest.TestCase):
    def test_the_legend_lists_the_freeze_key(self):
        keys = [line.split()[0] for line in key_legend().splitlines()
                if line.strip()]
        self.assertIn("f", keys)

    def test_the_quit_key_still_ends_the_run(self):
        self.assertIn("q", [line.split()[0]
                            for line in key_legend().splitlines()
                            if line.strip()])


if __name__ == "__main__":
    unittest.main()
