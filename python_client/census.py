"""The census: every message kind the Bench link delivered, counted, printed
at exit.

A kind this build cannot decode arrives from pymavlink as UNKNOWN_<id>, and is
listed here by its message id number rather than dropped, so a payload that
says something the simulator has never heard of is found out at exit instead
of silently unread.

The tally is a count of observations, so it belongs to the metrics record and
not to the raw event record: re-decoding an old capture against a wider
dialect is a new census over the same raw frames.
"""


class Census:
    """A count per message kind seen on the inbound link."""

    def __init__(self):
        self._counts = {}

    def note(self, kind):
        self._counts[kind] = self._counts.get(kind, 0) + 1

    def counts(self):
        return dict(self._counts)

    def kinds(self):
        return list(self._counts)

    def total(self):
        return sum(self._counts.values())

    @staticmethod
    def label(kind):
        """A kind as the census prints it: an undecodable one by its id
        number."""
        if kind.startswith("UNKNOWN_"):
            return "UNKNOWN id %s" % kind[len("UNKNOWN_"):]
        return kind

    def lines(self):
        """The census rows, most seen first, then by name so two runs of the
        same capture print the same block."""
        width = max([len(self.label(kind)) for kind in self._counts] or [0])
        ordered = sorted(self._counts.items(),
                         key=lambda item: (-item[1], self.label(item[0])))
        return ["  %s  %d" % (self.label(kind).ljust(width), count)
                for kind, count in ordered]
