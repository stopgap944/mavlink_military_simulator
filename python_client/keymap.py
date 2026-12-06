"""The key map. Digits select a Function row and nothing else; uppercase
letters drive the lifecycle; lowercase letters are global; a dash prefix
introduces a report-kind toggle.

The two deliberate misbehaviour keys are globals that stand outside the
ladder: `z` replays the last operation naming Instance epoch zero, which the
manager refuses STALE_INSTANCE, and `n` replays it naming Payload 0, a Payload
that cannot exist, which the manager refuses INVALID_TARGET.

The dash space is reserved for the report-kind toggles and is unassigned
here, so no other meaning is claimed for it.
"""
from collections import namedtuple

Action = namedtuple("Action", ("kind", "operand"))

OPERATIONS = {"A": "ARM", "T": "ACTIVATE", "D": "DEACTIVATE", "S": "DISARM"}

KEYS = {"q": Action("quit", None),
        "p": Action("cycle-payload", None),
        "f": Action("freeze", None),
        "t": Action("timesync", None),
        "X": Action("cancel", None),
        "z": Action("stale-epoch", None),
        "n": Action("impossible-target", None)}

for _key, _operation in OPERATIONS.items():
    KEYS[_key] = Action("operation", _operation)


def lookup(key):
    if not isinstance(key, str):
        return None
    if key in KEYS:
        return KEYS[key]
    if len(key) == 1 and key in "0123456789":
        return Action("select", 10 if key == "0" else int(key))
    if len(key) == 2 and key.startswith("-"):
        return Action("report-toggle", key[1])
    return None


LEGEND = (
    ("1-9", "select a Function row - digits select and do nothing else"),
    ("0", "select the tenth Function row"),
    ("p", "cycle the Payloads that have answered"),
    ("A", "arm the selected Function"),
    ("T", "activate the selected Function"),
    ("D", "deactivate the selected Function"),
    ("S", "disarm the selected Function"),
    ("X", "cancel the running request"),
    ("z", "replay the last operation naming Instance epoch zero"),
    ("n", "replay the last operation on a Payload that cannot exist"),
    ("f", "freeze the display - the recording keeps running"),
    ("t", "re-request the clock offset at a moment you choose"),
    ("q", "end the run"),
)

RESERVED_LEGEND = ("-<key>", "reserved for the report-kind toggles")


def legend():
    """The key legend, so the tool can be driven without reading its source.

    The dash line names the space without assigning it: the report-kind
    toggles that fill it arrive with the Stream rules ticket.
    """
    lines = ["key legend"]
    for key, meaning in LEGEND:
        lines.append("  %-5s %s" % (key, meaning))
    lines.append("  %-5s %s" % RESERVED_LEGEND)
    return "\n".join(lines) + "\n"
