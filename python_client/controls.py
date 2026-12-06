"""What the operator has selected: one Function row of the catalogue, and the
Payload cursor behind `p`.

Selection is a position over the catalogue's row order, so a digit means the
same row on screen and in the key press, and `p` walks the distinct Payloads
that have answered rather than the rows.
"""


class Controls:
    def __init__(self, catalogue):
        self.catalogue = catalogue
        self.index = 0
        self.payload_cursor = 0
        self.last_operation = {}

    def rows(self):
        return list(self.catalogue.rows.keys())

    def payload_ids(self):
        seen = []
        for payload_id, _function_id in self.rows():
            if payload_id not in seen:
                seen.append(payload_id)
        return seen

    def selected(self):
        rows = self.rows()
        if not rows or self.index >= len(rows):
            return None
        return rows[self.index]

    def select_row(self, number):
        """Select the Function row the operator counted to, 1-based."""
        rows = self.rows()
        if number < 1 or number > len(rows):
            return False
        self.index = number - 1
        self.payload_cursor = self._payload_position(self.selected()[0])
        return True

    def cycle_payload(self):
        """Move the selection to the first row of the next Payload."""
        payloads = self.payload_ids()
        if len(payloads) < 2:
            return False
        self.payload_cursor = (self.payload_cursor + 1) % len(payloads)
        self.index = self.rows().index((payloads[self.payload_cursor],
                                        self._first_function(
                                            payloads[self.payload_cursor])))
        return True

    def remember_operation(self, row, operation):
        self.last_operation[row] = operation

    def clamp(self):
        """Hold the selection inside the table after the rows changed
        underneath it - a rebuild can leave the table shorter or empty."""
        rows = self.rows()
        if not rows:
            self.index = 0
            self.payload_cursor = 0
            return
        self.index = min(self.index, len(rows) - 1)
        self.payload_cursor = self._payload_position(self.selected()[0])

    def last_ops(self, row):
        return self.last_operation.get(row)

    def _payload_position(self, payload_id):
        payloads = self.payload_ids()
        return payloads.index(payload_id) if payload_id in payloads else 0

    def _first_function(self, payload_id):
        for row_payload_id, function_id in self.rows():
            if row_payload_id == payload_id:
                return function_id
        return None
