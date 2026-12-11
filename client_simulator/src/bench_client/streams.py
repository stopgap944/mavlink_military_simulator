"""Stream rules on demand.

A Stream rule is installed with `MAV_CMD_SET_MESSAGE_INTERVAL` carried on
`COMMAND_LONG`: parameter 1 is the message id, 2 the interval in
microseconds, 3 the `payload_id`, 4 the `function_id`, 5 the record selector,
6 unused, 7 the response target. Removal is the identical rule at interval
`-1`. Zero is the wildcard at every selector level.

Every unused parameter goes out as zero, never NaN. The dialect permits a
client to leave an unused selector at NaN and reads it back as zero, but the
response target is fixed at zero by the selector table, and a query carrying
NaN in a parameter that must be zero is denied with `MAV_RESULT_DENIED` and
sends nothing; pymavlink's own default for an unwritten parameter is NaN.

The periodic state rate is a ladder - 50, 25, 10, 1 hertz - cycled by one
key, because the operator has no numeric entry and no line editor. The other
report kinds have no ladder: each toggle installs its rule at one fixed
interval, the guide's own wildcard rate of one second (Generic Payload
Protocol, "Stream Limits"). The device tick is a ceiling on delivery, not
an interval to ask for: a wildcard is charged the worst case it can select
- four Functions, or four records under each of four Functions where it
opens a record level too (ICD §3) - so the tick asked for 40 frames per
second, or 160 for the record-keyed kinds, and the dropper row's 6 fps
budget could never take either. At one second the function-keyed kinds
charge four and install on every shipped row; the record-keyed kinds
charge sixteen and stay refused on the lean row, the guide's own outcome -
"Stream Limits" refuses a 50 ms all-records MEASUREMENT wildcard too.

A refusal is repeated, not narrowed: no key installs a rule naming a
Function, so the operator is the narrowing agent. The protocol's
narrowing sentence ("Incomplete Exchanges") narrows a one-shot query,
not a rule; the reading is recorded in the contract's §10 and guide
§8 (issue #126).
"""
from collections import namedtuple

from bench_client import mavlink_military as mav

RATE_LADDER_HZ = (50, 25, 10, 1)

# The toggles' rung: the interval a report-kind toggle installs at - the
# guide's own wildcard rate. A wildcard is charged the worst case it can
# select: four Functions, four records under each of those where it opens
# a record level too (ICD §3). So this rung charges the function-keyed
# kinds four frames per second, inside even the dropper row's 6 fps
# budget, and the record-keyed kinds sixteen, which that row refuses as
# a rate its budget cannot take ("Stream Limits").
TOGGLE_INTERVAL_USEC = 1_000_000

# The dash space: one letter per report kind, each installing and removing
# its own Stream rule and its own region.
TOGGLE_KEYS = {"i": "PAYLOAD_INFO", "r": "PAYLOAD_RESOURCE",
               "n": "PAYLOAD_INHIBIT", "m": "PAYLOAD_MEASUREMENT"}

MESSAGE_IDS = {"PAYLOAD_STATE": mav.MAVLINK_MSG_ID_PAYLOAD_STATE,
               "PAYLOAD_INFO": mav.MAVLINK_MSG_ID_PAYLOAD_INFO,
               "PAYLOAD_RESOURCE": mav.MAVLINK_MSG_ID_PAYLOAD_RESOURCE,
               "PAYLOAD_INHIBIT": mav.MAVLINK_MSG_ID_PAYLOAD_INHIBIT,
               "PAYLOAD_MEASUREMENT": mav.MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT}

# The region a toggle adds, by report kind. The Function table already shows
# PAYLOAD_STATE per row, so the state rule adds no region of its own.
REGION_TITLES = {"PAYLOAD_INFO": "payload info",
                 "PAYLOAD_RESOURCE": "resource",
                 "PAYLOAD_INHIBIT": "inhibit",
                 "PAYLOAD_MEASUREMENT": "measurement"}

Rule = namedtuple("Rule", ("kind", "message_id", "interval_usec",
                           "payload_id", "function_id", "record"))


def next_rate(current_hz):
    """The next rung of the state rate ladder, wrapping past one hertz."""
    if current_hz not in RATE_LADDER_HZ:
        return RATE_LADDER_HZ[0]
    return RATE_LADDER_HZ[(RATE_LADDER_HZ.index(current_hz) + 1)
                          % len(RATE_LADDER_HZ)]


def interval_usec(hertz):
    return int(1e6 / hertz)


def hertz(interval_usec):
    return 1e6 / interval_usec


def rule_command(rule, target):
    """Install one Stream rule on the device."""
    return _command(rule, rule.interval_usec, target)


def removal_command(rule, target):
    """Remove the identical Stream rule: the same rule at interval -1."""
    return _command(rule, -1, target)


def _command(rule, interval_usec, target):
    return mav.MAVLink_command_long_message(
        target_system=target[0], target_component=target[1],
        command=mav.MAV_CMD_SET_MESSAGE_INTERVAL, confirmation=0,
        param1=float(rule.message_id), param2=float(interval_usec),
        param3=float(rule.payload_id), param4=float(rule.function_id),
        param5=float(rule.record), param6=0.0, param7=0.0)


class StreamRules:
    """What this Client has installed, by report kind, and what the ladder is
    currently set to. A rule the device cannot schedule is refused and
    changes nothing on the device, so the refusal puts the Client's own
    record back where it was rather than leaving it claiming a rule that was
    never installed.
    """

    def __init__(self):
        self.installed = {}
        self._previous = {}

    def install(self, kind, interval_usec, payload_id=0, function_id=0,
                record=0):
        """Record an installed rule and hand back the rule it replaced, if
        any, which is what a refusal has to put back."""
        rule = Rule(kind, MESSAGE_IDS[kind], interval_usec, payload_id,
                    function_id, record)
        self._previous[kind] = self.installed.get(kind)
        self.installed[kind] = rule
        return rule

    def remove(self, kind):
        """Drop the rule and hand back the rule that was on it, or None when
        there was nothing to remove."""
        rule = self.installed.pop(kind, None)
        self._previous[kind] = rule
        return rule

    def refuse(self, kind):
        """The device said no: restore the record to what it was before the
        command that was refused."""
        previous = self._previous.get(kind)
        if previous is None:
            self.installed.pop(kind, None)
        else:
            self.installed[kind] = previous
        return previous

    def interval_usec(self, kind):
        rule = self.installed.get(kind)
        return None if rule is None else rule.interval_usec

    def hertz(self, kind):
        interval = self.interval_usec(kind)
        return None if interval is None else hertz(interval)

    def enabled(self):
        """The kinds with a rule on them, in the order they were installed -
        the order a manager epoch move reinstalls them in."""
        return list(self.installed)

    def reinstall_list(self):
        return [self.installed[kind] for kind in self.enabled()]
