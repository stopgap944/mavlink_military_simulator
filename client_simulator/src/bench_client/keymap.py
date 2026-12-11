"""The key map. Digits select a Function row and nothing else; uppercase
letters drive the lifecycle; lowercase letters are global; a dash prefix
introduces a report-kind toggle.

The two deliberate misbehaviour keys are globals that stand outside the
ladder: `z` replays the last operation naming Instance epoch zero, which the
manager refuses STALE_INSTANCE, and `n` replays it naming Payload 0, a Payload
that cannot exist, which the manager refuses INVALID_TARGET.

`r` cycles the periodic state rate through the ladder, which is why there is
no numeric entry and no line editor, and `d` rebuilds the catalogue from the
wire after a different payload has been plugged in. The dash space belongs to
the report-kind toggles: one letter per report kind, each installing or
removing that kind's own Stream rule.
"""
from collections import namedtuple

from bench_client.streams import TOGGLE_KEYS

Action = namedtuple("Action", ("kind", "operand"))

OPERATIONS = {"A": "ARM", "T": "ACTIVATE", "D": "DEACTIVATE", "S": "DISARM"}

KEYS = {"q": Action("quit", None),
        "p": Action("cycle-payload", None),
        "f": Action("freeze", None),
        "t": Action("timesync", None),
        "r": Action("state-rate", None),
        "d": Action("re-discover", None),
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
        return Action("report-toggle", TOGGLE_KEYS.get(key[1]))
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
    ("r", "cycle the periodic state rate through 50, 25, 10, 1 hertz"),
    ("-i", "toggle the PAYLOAD_INFO Stream rule and its panel"),
    ("-r", "toggle the PAYLOAD_RESOURCE Stream rule and its panel"),
    ("-n", "toggle the PAYLOAD_INHIBIT Stream rule and its panel"),
    ("-m", "toggle the PAYLOAD_MEASUREMENT Stream rule and its panel"),
    ("d", "re-discover the Payloads and Functions from the wire"),
    ("f", "freeze the display - the recording keeps running"),
    ("t", "re-request the clock offset at a moment you choose"),
    ("q", "end the run"),
)


def legend():
    """The key legend, so the tool can be driven without reading its source.

    The dash lines are the report-kind toggles: each one installs or removes
    its own Stream rule and adds or removes its own panel.
    """
    lines = ["key legend"]
    for key, meaning in LEGEND:
        lines.append("  %-5s %s" % (key, meaning))
    return "\n".join(lines) + "\n"


def legend_rows():
    """The same key map in the few rows the screen layout can spare, each
    inside the 60-column tight budget, so the legend can sit on screen
    where the operator reads it instead of only in the commentary."""
    return (
        "digits select   p cycle Payload   X cancel",
        "A arm   T activate   D deactivate   S disarm",
        "z epoch 0   n bad Payload   r state rate   d re-discover",
        "-i -r -n -m panels   f freeze   t timesync   q quit",
    )
