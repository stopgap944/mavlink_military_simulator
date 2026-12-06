"""The screen diff as a pure function: the previous screen model and the new
one laid out from fresh observations in, the list of changed cells out.
This is what protects the requirement that only the affected area is
rewritten, which otherwise regresses invisibly.
"""
import unittest

from bench_client.screen import Cell, changed_cells, layout_regions, region


def one_region(lines, width=24, height=3, title="last exchange"):
    return layout_regions([region(title, lines)], width=width, height=height)


class UnchangedScreen(unittest.TestCase):
    def test_a_screen_unchanged_from_itself_asks_for_no_cells(self):
        screen = one_region(["ack 2.0 ms"])
        self.assertEqual(changed_cells(screen, screen), [])


class ChangedCells(unittest.TestCase):
    def test_a_changed_digit_is_one_changed_cell_at_its_position(self):
        previous = one_region(["ack 2.0 ms"])
        current = one_region(["ack 3.0 ms"])
        self.assertEqual(changed_cells(previous, current), [Cell(1, 4, "3")])

    def test_a_value_shortened_to_blank_still_reads_as_changed(self):
        previous = one_region(["state armed"])
        current = one_region(["state"])
        cells = changed_cells(previous, current)
        self.assertEqual(cells[0], Cell(1, 6, " "))
        self.assertEqual(len(cells), len("armed"))

    def test_a_change_inside_one_region_touches_only_that_region(self):
        before = layout_regions(
            [region("device panel", ["sys 2 comp 190"]),
             region("Functions", ["1 dropper/release"]),
             region("exchange log", ["send ARM request 1"], fill=True)],
            width=32, height=8)
        after = layout_regions(
            [region("device panel", ["sys 2 comp 190"]),
             region("Functions", ["1 dropper/release"]),
             region("exchange log", ["send ARM request 1",
                                     "acknowledgement ARM: ACCEPTED"],
                    fill=True)],
            width=32, height=8)
        cells = changed_cells(before, after)
        self.assertTrue(cells)
        self.assertEqual(sorted({cell.row for cell in cells}), [6])


class Layout(unittest.TestCase):
    def test_region_titles_are_laid_out_in_the_order_given(self):
        screen = layout_regions([region("device panel", []),
                                 region("Functions", [])],
                                width=20, height=4)
        self.assertTrue(screen.row(0).startswith("-- device panel"))
        self.assertTrue(screen.row(1).startswith("-- Functions"))

    def test_a_fill_region_shows_the_tail_of_its_lines(self):
        lines = ["line %d" % number for number in range(1, 31)]
        screen = layout_regions(
            [region("device panel", ["heartbeat 0.4 s old"]),
             region("exchange log", lines, fill=True)],
            width=24, height=5)
        self.assertTrue(screen.row(2).startswith("-- exchange log"))
        self.assertEqual(screen.row(3), "line 29".ljust(24))
        self.assertEqual(screen.row(4), "line 30".ljust(24))


if __name__ == "__main__":
    unittest.main()
