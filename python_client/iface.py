"""The terminal interface. The fixed-region renderer with dirty flags and
changed-cell diffs arrives with the panels ticket; until then runs draw
nothing.
"""


class NullInterface:
    def draw(self):
        pass
