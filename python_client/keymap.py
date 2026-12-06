"""The key map. Filled in by the controls tickets: digits select a Function,
uppercase letters drive the lifecycle, lowercase letters are global, a dash
prefix toggles a report kind.
"""

KEYS = {"q": "quit"}


def lookup(key):
    return KEYS.get(key)
