"""Story 51: the key legend is on screen, so a new engineer can drive the
tool without reading its source. The commentary print is not on screen -
the first forced draw clears it - so the session hands the compact legend
to the interface as its own keys region.

The region is soft: it is drawn whole or not at all, and it never
squeezes the exchange log out of its title row. On the 60x14 terminal
the panel ticket pinned as the tight budget there is no row the legend
can take, and the log keeps what it has - which is exactly what the
pinned budget test says happens today."""
import io
import tempfile
import unittest

from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from bench_client.transport import FakeLink
from wiretest import RecordingTerminal, from_device, heartbeat, payload_info


def legend_run(width=80, height=24, keys=()):
    inbound = [from_device(heartbeat()), None,
               from_device(payload_info(payload_id=12, function_id=1,
                                        function_label=b"release")),
               None]
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    panels = Panels(terminal, clock=clock, width=width, height=height)
    with tempfile.TemporaryDirectory() as run_dir:
        session.run(link=FakeLink(inbound), keys=keys, clock=clock,
                    out=io.StringIO(), run_dir=run_dir, interface=panels)
    return panels, terminal.text()


class TheLegendOnScreen(unittest.TestCase):
    def setUp(self):
        # The freeze press forces a second draw over the opening one.
        self.panels, self.text = legend_run(keys=("f", session.WAIT))

    def test_the_legend_is_on_the_screen(self):
        self.assertIn("-- keys", self.text)

    def test_the_screen_lets_the_new_engineer_drive_without_the_source(self):
        self.assertIn("q quit", self.text)
        self.assertIn("A arm", self.text)
        self.assertIn("-i -r -n -m", self.text)

    def test_the_legend_survives_a_later_draw(self):
        self.assertIn("-- keys", self.text)

    def test_the_keys_region_sits_between_the_rates_and_the_log(self):
        rates = self.panels.region_rows("stream rates")
        keys = self.panels.region_rows("keys")
        log = self.panels.region_rows("exchange log")
        self.assertLess(rates[0], keys[0])
        self.assertLess(keys[1], log[0])
        self.assertEqual(log[1], 23)


class TheTightBudget(unittest.TestCase):
    def test_on_a_14_row_terminal_the_log_keeps_its_rows_not_the_legend(self):
        panels, text = legend_run(width=60, height=14)
        self.assertIn("-- exchange log", text)
        self.assertIsNone(panels.region_rows("keys"))


if __name__ == "__main__":
    unittest.main()
