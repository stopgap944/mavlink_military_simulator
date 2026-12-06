"""The staleness rule a Function row reads.

Three states, worded so quiet is never mistaken for unchanged: the row never
reported, the row is current, and the row has gone stale.

What counts as stale comes from the report itself first. A report that
carries a validity period - `valid_for_msec` in the state, resource, inhibit
and measurement reports - is stale once that period has run out, because the
device said no more than that about how long it stood for. A report that
carries none is measured against twice the interval of the Stream rule that
installed it, which is what the Client asked for and can hold the device to.
PAYLOAD_INFO is the standing case for the second reading: it carries no
validity period at all, so a staleness rule built on validity alone breaks on
it.

With neither a validity period nor an installed interval there is nothing to
measure against, and the row shows its age with no verdict rather than
inventing a limit the device never promised.
"""
from collections import namedtuple

NEVER = "never reported"
CURRENT = "current"
STALE = "stale"

VALIDITY_LIMIT = "validity"
TWICE_INSTALLED_LIMIT = "2x rule"

State = namedtuple("State", ("state", "age_usec", "limit_usec",
                             "limit_source"))


def limit_usec(valid_usec=None, installed_interval_usec=None):
    """The freshness limit and where it came from, or (None, None) when
    nothing bounds the report."""
    if valid_usec:
        return valid_usec, VALIDITY_LIMIT
    if installed_interval_usec and installed_interval_usec > 0:
        return 2 * installed_interval_usec, TWICE_INSTALLED_LIMIT
    return None, None


def classify(last_usec, now_usec, valid_usec=None,
             installed_interval_usec=None):
    """One row's state at now: never reported, current, or stale. `last_usec`
    is when the last report of that kind arrived at that row and
    `valid_usec` the period it carried, or None when it carried none."""
    if last_usec is None:
        return State(NEVER, None, None, None)
    age_usec = now_usec - last_usec
    limit, source = limit_usec(valid_usec, installed_interval_usec)
    if limit is not None and age_usec > limit:
        return State(STALE, age_usec, limit, source)
    return State(CURRENT, age_usec, limit, source)
