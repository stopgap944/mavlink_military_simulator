"""Five fixed regions on the screen - device panel, Function table, last
exchange, stream rates, and one bounded exchange log - laid out from a list
of regions so the report-kind toggles can add and remove one without
anything hardcoded to five rows.
"""
import io
import tempfile
import unittest

from bench_client import session
from bench_client.iface import Panels
from bench_client.transport import FakeLink
from wiretest import RecordingTerminal, from_device, heartbeat, payload_info

FIXED = ("device panel", "Functions", "last exchange", "stream rates",
         "exchange log")


def one_function():
    return [from_device(heartbeat()), None,
            from_device(payload_info(payload_id=12, function_id=1,
                                     function_label=b"release")),
            None]


def panel_run(inbound, keys=(), configure=None):
    terminal = RecordingTerminal()
    interface = Panels(terminal, clock=lambda: 0)
    if configure is not None:
        configure(interface)
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=FakeLink(inbound), keys=keys,
                             clock=lambda: 0, out=io.StringIO(),
                             run_dir=run_dir, interface=interface)
    return interface, terminal, result


def title_rows(terminal):
    """The screen row each region title was drawn on."""
    rows = {}
    for index, line in enumerate(terminal.rows()):
        title = line[3:].rstrip().rstrip("-").rstrip()
        if line.startswith("-- ") and title not in rows:
            rows[title] = index
    return rows


class FiveRegions(unittest.TestCase):
    def setUp(self):
        _, self.terminal, _ = panel_run(one_function())
        self.text = self.terminal.text()

    def test_the_five_fixed_regions_are_all_on_screen(self):
        for title in FIXED:
            self.assertIn("-- %s" % title, self.text)

    def test_the_function_table_lists_the_advertised_row_by_display_label(self):
        self.assertIn("dropper/release", self.text)

    def test_the_function_table_marks_the_selected_row(self):
        self.assertIn(">1", self.text)

    def test_the_device_panel_names_the_device_and_its_heartbeat_age(self):
        self.assertIn("device sys 2 comp 190", self.text)
        self.assertIn("heartbeat", self.text)

    def test_the_last_exchange_reads_empty_before_any_press(self):
        self.assertIn("nothing sent yet", self.text)


class RegionsFromAList(unittest.TestCase):
    def test_an_added_region_lands_between_the_rates_and_the_log(self):
        _, terminal, _ = panel_run(
            one_function(),
            configure=lambda i: i.set_region("resource", ["resource 0"]))
        rows = title_rows(terminal)
        self.assertLess(rows["stream rates"], rows["resource"])
        self.assertLess(rows["resource"], rows["exchange log"])

    def test_an_added_region_shrinks_the_log_and_moves_nothing_above_it(self):
        baseline, _, _ = panel_run(one_function())
        grown, _, _ = panel_run(
            one_function(),
            configure=lambda i: i.set_region("resource",
                                             ["resource 0", "resource 1"]))
        for title in FIXED[:4]:
            self.assertEqual(baseline.region_rows(title),
                             grown.region_rows(title))
        base_first, base_last = baseline.region_rows("exchange log")
        grown_first, grown_last = grown.region_rows("exchange log")
        self.assertEqual(grown_last, base_last)
        self.assertEqual(grown_first - base_first, 3)  # title + its two rows

    def test_a_removed_region_leaves_no_trace(self):
        def set_then_remove(interface):
            interface.set_region("resource", ["resource 0"])
            interface.remove_region("resource")

        baseline, _, _ = panel_run(one_function())
        shrunk, terminal, _ = panel_run(one_function(),
                                        configure=set_then_remove)
        self.assertNotIn("-- resource", terminal.text())
        self.assertEqual(shrunk.region_rows("exchange log"),
                         baseline.region_rows("exchange log"))


if __name__ == "__main__":
    unittest.main()
