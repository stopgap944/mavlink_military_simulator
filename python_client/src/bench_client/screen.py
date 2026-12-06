"""The screen model and the screen diff, both pure.

A Screen is the fixed grid of character cells the regions lay out into.
layout_regions takes a list of regions - the five fixed ones plus any a
report-kind toggle adds - so the layout is never hardcoded to a row count.
changed_cells takes the previous screen model and the new one and returns
exactly the cells that differ: a screen unchanged from itself asks for no
cells at all, and a change inside one region touches only that region's
rows. That is the guard against the flood of reports rewriting the whole
screen, which regresses invisibly if nothing checks it.
"""
from collections import namedtuple

Cell = namedtuple("Cell", ("row", "col", "char"))

Region = namedtuple("Region", ("title", "lines", "fill", "soft"))


def region(title, lines=(), fill=False, soft=False):
    """One region for the layout: its title, its lines, whether it absorbs
    the rows left over, and whether it is soft. A soft region is drawn
    whole or not at all - it never squeezes the rest of the layout - so
    the key legend shows where the terminal has rows for it and steps
    aside on the tight budget where it has none."""
    return Region(title, lines if callable(lines) else list(lines), fill,
                  soft)


class Screen:
    """A fixed grid of character cells, every row the same width."""

    def __init__(self, rows=(), width=0, height=0):
        self.width = max([width] + [len(row) for row in rows])
        self.height = max(height, len(rows))
        self._rows = tuple(rows)

    def row(self, index):
        if index < 0 or index >= self.height:
            return ""
        return self._rows[index].ljust(self.width, " ") if \
            index < len(self._rows) else " " * self.width

    def __eq__(self, other):
        return isinstance(other, Screen) and \
            self.height == other.height and \
            all(self.row(r) == other.row(r) for r in range(self.height))

    def __ne__(self, other):
        return not self.__eq__(other)


def _title_row(title, width):
    return ("-- %s " % title).ljust(width, "-")[:width]


def layout_regions(regions, width, height):
    """Stack the regions top to bottom into a screen of the given size.

    A region with fill set absorbs the rows left over - that is the exchange
    log, which scrolls inside its own area and shrinks when another region
    appears, so nothing above it moves. Adding a region to the list is all
    a report-kind toggle has to do.
    """
    rows = []
    for spec in regions:
        if len(rows) >= height:
            break
        if spec.soft and len(rows) + 1 + len(spec.lines) > height:
            continue
        rows.append(_title_row(spec.title, width))
        if spec.fill:
            budget = height - len(rows)
            body = spec.lines[-budget:] if budget > 0 else []
            rows.extend(body)
            rows.extend([""] * (budget - len(body)))
        else:
            rows.extend(spec.lines)
    rows = [row[:width].ljust(width, " ") for row in rows[:height]]
    rows.extend([" " * width] * (height - len(rows)))
    return Screen(tuple(rows), width=width, height=height)


def changed_cells(previous, current):
    """The cells that differ between two screen models, with the character
    the rewrite has to put down. No state, no terminal: previous screen
    model plus the new observation laid out, list of changed cells out."""
    cells = []
    for row_index in range(max(previous.height, current.height)):
        before = previous.row(row_index)
        after = current.row(row_index)
        for col in range(max(len(before), len(after))):
            char = after[col] if col < len(after) else " "
            was = before[col] if col < len(before) else " "
            if char != was:
                cells.append(Cell(row_index, col, char))
    return cells
