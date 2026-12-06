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
