"""Rendering is coalesced to about ten hertz regardless of stream rate -
draws follow the injected clock, never the frame count - while the raw
record keeps every frame at full rate. The clock is walked, so the bound
is asserted, not measured.
"""
import io
import json
import os
import tempfile
import unittest

from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from wiretest import (RecordingTerminal, ScheduledLink, from_device,
                      heartbeat, payload_info, payload_state)

FRAMES = 30


def flooded_inbound():
    return ([from_device(heartbeat()), None,
             from_device(payload_info(payload_id=12, function_id=1,
                                      function_label=b"release")),
             None]
            + [item for index in range(1, FRAMES + 1)
               for item in (from_device(payload_state(12, 1,
                                                      report_sequence=index)),
                            None)])


def flood_run(at):
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock)
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=ScheduledLink(flooded_inbound(), at, clock),
                    keys=(session.WAIT,) * FRAMES, clock=clock,
                    out=io.StringIO(), run_dir=run_dir,
                    interface=panels)
        with open(os.path.join(run_dir, "events.jsonl")) as fh:
            events = [json.loads(line) for line in fh]
    return panels, terminal, events


def region_text(panels, terminal, title):
    first, last = panels.region_rows(title)
    return "\n".join(terminal.rows()[first:last + 1])


class CoalescedDraws(unittest.TestCase):
    def test_thirty_reports_at_one_instant_draw_once(self):
        panels, _terminal, _events = flood_run([0] * (4 + 2 * FRAMES))
        self.assertEqual(panels.render_count, 1)

    def test_the_raw_record_kept_every_frame_anyway(self):
        panels, _terminal, events = flood_run([0] * (4 + 2 * FRAMES))
        states = [row for row in events
                  if row["dir"] == "rx" and row["msg"] == "PAYLOAD_STATE"]
        self.assertEqual(len(states), FRAMES)

    def test_thirty_reports_over_six_hundred_milliseconds_draw_six_times(self):
        at = [0] * 4
        for index in range(1, FRAMES + 1):
            at += [index * 20_000] * 2
        panels, _terminal, _events = flood_run(at)
        self.assertEqual(panels.render_count, 1 + FRAMES * 20_000 // 100_000)

    def test_the_rates_region_reports_the_delivered_rate_of_the_flood(self):
        at = [0] * 4
        for index in range(1, FRAMES + 1):
            at += [index * 20_000] * 2
        panels, terminal, _events = flood_run(at)
        text = region_text(panels, terminal, "stream rates")
        self.assertIn("PAYLOAD_STATE", text)
        self.assertIn("delivered 50.0 Hz", text)
        self.assertIn("n=%d" % FRAMES, text)


if __name__ == "__main__":
    unittest.main()
