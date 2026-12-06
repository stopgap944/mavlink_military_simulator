"""The catalogue: Payloads and Functions discovered from the wire, and the
rung of the discovery ladder the session landed on.

Rung 1 is the wildcard PAYLOAD_INFO request answered; rung 2 is PAYLOAD_INFO
arriving unsolicited, as the contract has the manager send it after startup
and on every change; rung 3 is Function rows built from the
(payload_id, function_id) pairs seen in arriving state reports - a labelled
degradation, rows reading observed, not advertised, every key kept
pressable because there are no capability flags to gate on, and renewal duty
unknown because there is no activation pattern behind the row.
"""

UNKNOWN = None

PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS = 85
PAYLOAD_ACTIVATION_PATTERN_INDEFINITE = 60


def label(value):
    if isinstance(value, (bytes, bytearray)):
        data = bytes(value)
    elif isinstance(value, (list, tuple)):
        data = bytes(bytearray(value))
    elif isinstance(value, str):
        return value.split("\0", 1)[0]
    else:
        return str(value)
    return data.split(b"\0", 1)[0].decode("ascii", "replace")


class FunctionRow:
    def __init__(self, payload_id, function_id, advertised):
        self.payload_id = payload_id
        self.function_id = function_id
        self.advertised = advertised
        self.payload_label = None
        self.function_label = None
        self.function_type = UNKNOWN
        self.capability_flags = UNKNOWN
        self.activation_pattern = UNKNOWN
        self.instance_epoch = UNKNOWN
        self.descriptor_revision = UNKNOWN

    @property
    def renewal_duty(self):
        # Unknown until an activation pattern is advertised behind the row.
        if self.activation_pattern is UNKNOWN:
            return UNKNOWN
        if self.activation_pattern in (PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS,
                                       PAYLOAD_ACTIVATION_PATTERN_INDEFINITE):
            return "renews while active"
        return "none once reported"

    @property
    def pressable(self):
        # Every key stays pressable: gating operations on capability flags
        # arrives with the controls ticket, and a rung-three row has no
        # flags to gate on at all.
        return True

    def display_label(self):
        if self.function_label is not None:
            return "%s/%s" % (self.payload_label, self.function_label)
        return "fn %d" % self.function_id


class Catalogue:
    def __init__(self):
        self.rows = {}
        self.rung = None
        self.descriptor_revision = UNKNOWN
        self.catalogue_state = None
        self._answered = 0
        self._unsolicited = 0

    def note_info(self, msg, answered):
        key = (msg.payload_id, msg.function_id)
        row = self.rows.get(key)
        if row is None:
            row = FunctionRow(*key, advertised=True)
            self.rows[key] = row
        row.advertised = True
        row.payload_label = label(msg.payload_label)
        row.function_label = label(msg.function_label)
        row.function_type = msg.function_type
        row.capability_flags = msg.capability_flags
        row.activation_pattern = msg.activation_pattern
        row.instance_epoch = msg.instance_epoch
        # descriptor_revision 0 reads as unknown; the session holds one
        # value, so a repeat under one key is never a profile mismatch.
        if msg.descriptor_revision != 0:
            row.descriptor_revision = msg.descriptor_revision
            if self.descriptor_revision is UNKNOWN:
                self.descriptor_revision = msg.descriptor_revision
        if answered:
            self._answered += 1
        else:
            self._unsolicited += 1

    def note_state(self, msg):
        key = (msg.payload_id, msg.function_id)
        row = self.rows.get(key)
        if row is None:
            row = FunctionRow(*key, advertised=False)
            self.rows[key] = row
        # A row with no PAYLOAD_INFO behind it still has to be aimed at an
        # Instance, and the state report is the only epoch it will ever have.
        if row.instance_epoch is UNKNOWN:
            row.instance_epoch = msg.instance_epoch

    def note_catalogue_status(self, msg):
        self.catalogue_state = msg.catalogue_state

    def reset(self):
        """Clear the rows and the counters ahead of a rebuild from the wire,
        so a payload that has been swapped for another does not leave its
        rows behind."""
        self.rows = {}
        self.rung = None
        self.descriptor_revision = UNKNOWN
        self.catalogue_state = None
        self._answered = 0
        self._unsolicited = 0

    def resolve_rung(self):
        if self._answered:
            self.rung = 1
        elif self._unsolicited:
            self.rung = 2
        else:
            self.rung = 3
        return self.rung

    def print(self, out):
        out.write("discovery rung %d%s\n" % (self.rung, _RUNG_NOTE[self.rung]))
        for row in self.rows.values():
            if row.advertised:
                out.write("payload %d function %d  %s  type=%s caps=%s "
                          "pat=%s epoch=%s descriptor=%s\n" % (
                              row.payload_id, row.function_id,
                              row.display_label(), row.function_type,
                              row.capability_flags, row.activation_pattern,
                              row.instance_epoch,
                              row.descriptor_revision if
                              row.descriptor_revision is not UNKNOWN
                              else "unknown"))
            else:
                out.write("payload %d function %d  observed, not advertised"
                          "  renewal duty unknown\n" % (
                              row.payload_id, row.function_id))


_RUNG_NOTE = {
    1: ": PAYLOAD_INFO answered the wildcard request",
    2: ": PAYLOAD_INFO arrived unsolicited",
    3: ": observed, not advertised",
}
