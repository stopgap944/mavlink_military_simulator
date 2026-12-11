"""Per-exchange latency, measured on the host clock and labelled host-side,
because the USB-to-serial hop is invisible at both ends.

Two groups stay apart. The acknowledgement is the first
PAYLOAD_OPERATION_STATUS under a correlation key: the device handles an
inbound frame inline, so it is not tick-delayed. Everything after it is a
stage report, and stage changes land on the device's 100 ms tick, so a
stage-to-stage delta describes the device schedule and not the link. Merging
the two would read the tick as latency.
"""
from collections import namedtuple

from bench_client.operations import is_final_stage, refusal_owner, result_name, stage_name

HOST_CLOCK = "host-side"

Status = namedtuple("Status", ("host_usec", "stage", "result", "stage_code",
                               "result_code"))

StatusNote = namedtuple(
    "StatusNote",
    ("exchange", "ack", "first_report", "stage", "result", "owner",
     "command_to_usec", "since_prev_usec", "previous_stage",
     "current_instance_epoch"))


class Exchange:
    def __init__(self, request_id, session_id, requester, operation,
                 payload_id, function_id, instance_epoch, command_usec):
        self.request_id = request_id
        self.session_id = session_id
        self.requester = requester
        self.operation = operation
        self.payload_id = payload_id
        self.function_id = function_id
        self.instance_epoch = instance_epoch
        self.command_usec = command_usec
        self.statuses = []

    @property
    def stage_reports(self):
        return self.statuses[1:]

    @property
    def still_running(self):
        return not (self.statuses and
                    is_final_stage(self.statuses[-1].stage_code))


class Exchanges:
    """One entry per operation this Client put on the wire."""

    def __init__(self):
        self.entries = []
        self._next_request_id = 1

    def begin(self, operation, payload_id, function_id, instance_epoch,
              command_usec, session_id, requester, request_id=None):
        """Open one exchange. request_id reuses a key - only the resend of
        a TEMPORARILY_REJECTED request does that; None takes the next id."""
        if request_id is None:
            request_id = self._next_request_id
            self._next_request_id += 1
        exchange = Exchange(request_id, session_id, requester, operation,
                            payload_id, function_id, instance_epoch,
                            command_usec)
        self.entries.append(exchange)
        return exchange

    def same_key_retry(self, operation, payload_id, function_id,
                       instance_epoch):
        """The last exchange when a press repeats it exactly and the device
        answered it TEMPORARILY_REJECTED - the one refusal that leaves the
        outcome unknown, which the protocol recovers by resending the
        identical request under the same key rather than a new one
        (generic_payload, Request Resent After No Room)."""
        if not self.entries:
            return None
        last = self.entries[-1]
        if (last.operation, last.payload_id, last.function_id,
                last.instance_epoch) != (operation, payload_id,
                                         function_id, instance_epoch):
            return None
        if (last.statuses
                and last.statuses[-1].result == "TEMPORARILY_REJECTED"):
            return last
        return None

    def match(self, session_id, request_id, requester):
        """The status correlation key: requester identity, session, request.
        A reused key - the same-key resend - leaves several entries with the
        same correlation key; the reversed walk hands the status to the
        newest press, the one the device is answering."""
        for exchange in reversed(self.entries):
            if (exchange.session_id == session_id
                    and exchange.request_id == request_id
                    and exchange.requester == requester):
                return exchange
        return None

    def note_status(self, exchange, host_usec, stage, result,
                    current_instance_epoch=None):
        """Record one status against its exchange and say what it was."""
        previous = exchange.statuses[-1] if exchange.statuses else None
        exchange.statuses.append(Status(host_usec, stage_name(stage),
                                        result_name(result), stage, result))
        return StatusNote(
            exchange=exchange,
            ack=previous is None,
            first_report=previous is not None and len(exchange.statuses) == 2,
            stage=stage_name(stage),
            result=result_name(result),
            owner=refusal_owner(result),
            command_to_usec=host_usec - exchange.command_usec,
            since_prev_usec=None if previous is None
            else host_usec - previous.host_usec,
            previous_stage=None if previous is None else previous.stage,
            current_instance_epoch=current_instance_epoch)

    def running(self):
        """The most recent exchange the device has not finished reporting."""
        for exchange in reversed(self.entries):
            if exchange.still_running:
                return exchange
        return None

    def unanswered(self):
        """The exchanges no status ever came back for."""
        return [exchange for exchange in self.entries if not exchange.statuses]

    def rows(self):
        return [self._row(exchange) for exchange in self.entries]

    def _row(self, exchange):
        ack = exchange.statuses[0] if exchange.statuses else None
        reports = exchange.stage_reports
        deltas = [reports[index].host_usec - reports[index - 1].host_usec
                  for index in range(1, len(reports))]
        return {
            "metric": "exchange",
            "request_id": exchange.request_id,
            "operation": exchange.operation,
            "payload_id": exchange.payload_id,
            "function_id": exchange.function_id,
            "instance_epoch": exchange.instance_epoch,
            "clock": HOST_CLOCK,
            "command_host_usec": exchange.command_usec,
            "ack_host_usec": None if ack is None else ack.host_usec,
            "command_to_ack_host_usec": None if ack is None
            else ack.host_usec - exchange.command_usec,
            "ack_stage": None if ack is None else ack.stage,
            "ack_result": None if ack is None else ack.result,
            "first_stage_report_host_usec": None if not reports
            else reports[0].host_usec,
            "command_to_first_stage_report_host_usec": None if not reports
            else reports[0].host_usec - exchange.command_usec,
            "stage_deltas_host_usec": deltas,
            "stage_reports": [{"host_usec": status.host_usec,
                               "stage": status.stage,
                               "result": status.result}
                              for status in reports],
        }
