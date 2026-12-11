"""Wire helpers for the session-seam tests: pack device-side frames and
decode what the session put on the wire. Not a test module itself.
"""
import re

from bench_client import mavlink_military as mav
from bench_client import session

DEV_SYS, DEV_COMP = 2, 190
# The identity a session runs under, so a helper's answer matches the requester
# the session names on the wire instead of a copy someone typed here.
CLIENT_SYS, CLIENT_COMP = session.DEFAULT_SYS_ID, session.DEFAULT_COMP_ID


def device_link(inbound=None):
    from bench_client.transport import FakeLink
    return FakeLink(inbound)


def from_device(msg, v1=False, sys_id=DEV_SYS, comp_id=DEV_COMP):
    """Pack a message as the device (sys 2, comp 190) would put it - or as
    another component on the link, when sys_id/comp_id say so; v1=True packs
    on the older wire version.
    """
    dev = mav.MAVLink(None, srcSystem=sys_id, srcComponent=comp_id)
    return bytes(msg.pack(dev, force_mavlink1=v1))


def unknown_frame(message_id=3, payload=b"\x01\x02\x03", sys_id=DEV_SYS,
                  comp_id=DEV_COMP, sequence=7):
    """A v2 frame carrying a message id this dialect does not define, hand
    built rather than packed: no crc_extra is known for an id the dialect has
    no row for, so the parser hands it up as an unread message.
    """
    return bytes([mav.PROTOCOL_MARKER_V2, len(payload), 0, 0, sequence,
                  sys_id, comp_id, message_id & 0xFF,
                  (message_id >> 8) & 0xFF, 0]) + payload + bytes([0, 0])


def decode(frames):
    parser = mav.MAVLink(None, srcSystem=1, srcComponent=0)
    decoded = []
    for frame in frames:
        decoded.extend(parser.parse_buffer(bytes(frame)))
    return decoded


def payload_info(payload_id=12, function_id=1, function_type=502,
                 capability_flags=511, activation_pattern=51,
                 instance_epoch=1, descriptor_revision=0,
                 payload_label=b"dropper", function_label=b"release"):
    return mav.MAVLink_payload_info_message(
        observation_time_usec=1000, instance_epoch=instance_epoch,
        time_uncertainty_usec=0, descriptor_revision=descriptor_revision,
        capability_flags=capability_flags, payload_id=payload_id,
        function_id=function_id, function_type=function_type,
        original_system_id=DEV_SYS, original_component_id=DEV_COMP,
        time_basis=51, payload_category=0,
        activation_pattern=activation_pattern,
        payload_label=payload_label, function_label=function_label)


def payload_state(payload_id, function_id, instance_epoch=1,
                  report_sequence=1, valid_for_msec=1000):
    return mav.MAVLink_payload_state_message(
        observation_time_usec=1000, instance_epoch=instance_epoch,
        report_sequence=report_sequence,
        valid_for_msec=valid_for_msec, time_uncertainty_usec=0,
        payload_id=payload_id, function_id=function_id,
        original_system_id=DEV_SYS,
        original_component_id=DEV_COMP, time_basis=51, availability=0,
        activation_state=0, health=0, data_quality=0, change_source=0,
        change_requester_system_id=0, change_requester_component_id=0,
        self_activation=0)


def payload_resource(payload_id, function_id, instance_epoch=1,
                     resource_id=1, remaining_count=8, capacity=8,
                     valid_for_msec=1000, report_sequence=1):
    return mav.MAVLink_payload_resource_message(
        observation_time_usec=1000, instance_epoch=instance_epoch,
        report_sequence=report_sequence, valid_for_msec=valid_for_msec,
        time_uncertainty_usec=0, replenishment_epoch=1,
        remaining_count=remaining_count, capacity=capacity,
        payload_id=payload_id, function_id=function_id,
        resource_id=resource_id, original_system_id=DEV_SYS,
        original_component_id=DEV_COMP, time_basis=51, resource_state=0)


def payload_inhibit(payload_id, function_id, instance_epoch=1, inhibit_id=1,
                    valid_for_msec=1000, report_sequence=1):
    return mav.MAVLink_payload_inhibit_message(
        observation_time_usec=1000, instance_epoch=instance_epoch,
        report_sequence=report_sequence, valid_for_msec=valid_for_msec,
        time_uncertainty_usec=0, payload_id=payload_id,
        function_id=function_id, inhibit_id=inhibit_id, measurement_id=0,
        original_system_id=DEV_SYS, original_component_id=DEV_COMP,
        reason_source_component_id=0, time_basis=51, inhibit_state=0,
        inhibit_reason=0, measurement_role=0)


def payload_measurement(payload_id, function_id, instance_epoch=1,
                        measurement_id=1, value=0.0, valid_for_msec=1000,
                        report_sequence=1, measurement_kind=1):
    return mav.MAVLink_payload_measurement_message(
        observation_time_usec=1000, instance_epoch=instance_epoch,
        value=value, report_sequence=report_sequence,
        valid_for_msec=valid_for_msec, time_uncertainty_usec=0,
        measurement_flags=0, payload_id=payload_id, function_id=function_id,
        measurement_id=measurement_id, original_system_id=DEV_SYS,
        original_component_id=DEV_COMP, time_basis=51,
        measurement_kind=measurement_kind, measurement_validity=0, health=0,
        uncertainty=0.0, valid_minimum=0.0, valid_maximum=0.0)


def payload_catalogue_status(manager_epoch=1, catalogue_state=None,
                             payload_count=1, function_count=3,
                             report_sequence=1):
    """A PAYLOAD_CATALOGUE_STATUS as this device answers one: the catalogue
    is served over read-only FTP, so it reads AVAILABLE with the counts
    still honest, and manager_epoch carries the manager's restart identity."""
    return mav.MAVLink_payload_catalogue_status_message(
        manager_epoch=manager_epoch, observation_time_usec=1000,
        catalogue_revision=0, catalogue_file_crc=0,
        report_sequence=report_sequence, request_id=0, session_id=0,
        payload_count=payload_count, function_count=function_count,
        original_system_id=DEV_SYS, original_component_id=DEV_COMP,
        requester_system_id=CLIENT_SYS, requester_component_id=CLIENT_COMP,
        catalogue_state=mav.PAYLOAD_CATALOGUE_STATE_AVAILABLE
        if catalogue_state is None else catalogue_state,
        time_basis=51, definition_manifest_sha256=[0] * 32,
        target_system=CLIENT_SYS, target_component=CLIENT_COMP)


def command_ack(command, result):
    return mav.MAVLink_command_ack_message(
        command=command, result=result, progress=0, result_param2=0,
        target_system=CLIENT_SYS, target_component=CLIENT_COMP)


def operation_status(request_id=1, stage=None, result=None, session_id=1,
                     operation=60, payload_id=12, function_id=1,
                     requested_instance_epoch=1, current_instance_epoch=1,
                     requester_system_id=CLIENT_SYS,
                     requester_component_id=CLIENT_COMP,
                     result_time_usec=1000):
    """A PAYLOAD_OPERATION_STATUS as the device answers one, correlated to
    request_id under the Client's own requester identity by default."""
    return mav.MAVLink_payload_operation_status_message(
        result_time_usec=result_time_usec,
        requested_instance_epoch=requested_instance_epoch,
        current_instance_epoch=current_instance_epoch,
        cancel_time_usec=0, request_id=request_id, session_id=session_id,
        descriptor_revision=0, payload_id=payload_id,
        function_id=function_id, profile_version=0, action_id=0,
        property_id=0, binding_id=0, responder_system_id=DEV_SYS,
        responder_component_id=DEV_COMP, time_basis=51,
        operation=operation,
        stage=mav.PAYLOAD_OPERATION_STAGE_ACCEPTED if stage is None else stage,
        result=mav.PAYLOAD_OPERATION_RESULT_UNKNOWN if result is None
        else result,
        progress_pct=0, output_len=0, target_system=requester_system_id,
        target_component=requester_component_id,
        requester_system_id=requester_system_id,
        requester_component_id=requester_component_id,
        preempting_system_id=0, preempting_component_id=0,
        output=[0] * 255)


def timesync_reply(marker, device_usec, target=None):
    """A TIMESYNC answer as this firmware sends one, per common.xml: the
    request's marker mirrored back in ts1, the device clock in nanoseconds in
    tc1, and the target set to the requester it is answering."""
    target = target or (CLIENT_SYS, CLIENT_COMP)
    return mav.MAVLink_timesync_message(ts1=marker, tc1=device_usec * 1000,
                                        target_system=target[0],
                                        target_component=target[1])


class ScheduledLink:
    """A fake link that drives the injected host clock, so a receipt lands at
    a time the test chose instead of one it measured.

    inbound is frame bytes, or None for the idle marker that ends a batch.
    at is a parallel list of host microseconds: before each inbound entry is
    handed up, the clock's value moves to that entry's time. A shorter list
    leaves the clock where it is, which is what times a key press - a press
    happens at the time of the batch that preceded it. clock is the test's
    SteppedClock held at step zero.
    """

    def __init__(self, inbound=None, at=None, clock=None):
        self._inbound = list(inbound or [])
        self._at = list(at or [])
        self._clock = clock
        self.sent = []

    def read(self):
        if not self._inbound:
            return None
        chunk = self._inbound.pop(0)
        if self._at and self._clock is not None:
            self._clock.value = self._at.pop(0)
        return None if chunk is None else bytes(chunk)

    def write(self, frame):
        self.sent.append(bytes(frame))

    def close(self):
        pass


def heartbeat():
    return mav.MAVLink_heartbeat_message(
        type=0, autopilot=8, base_mode=0, custom_mode=0,
        system_status=4, mavlink_version=3)


class LoggedLink:
    """A link that records every frame it is asked to write into a shared log,
    so the order of a print against a frame on the wire is observable.

    The log holds ("wire", frame) entries; the paired LogTerminal appends
    ("printed", text) entries to the same list.
    """

    def __init__(self, log, inbound=None):
        from bench_client.transport import FakeLink
        self.log = log
        self.inner = FakeLink(inbound)
        self.sent = self.inner.sent

    def read(self):
        return self.inner.read()

    def write(self, frame):
        self.log.append(("wire", bytes(frame)))
        self.inner.write(frame)

    def close(self):
        self.inner.close()


class LogTerminal:
    """A terminal that appends what it is asked to print to a shared log."""

    def __init__(self, log):
        self.log = log

    def write(self, text):
        self.log.append(("printed", text))

    def printed(self):
        return "".join(text for kind, text in self.log if kind == "printed")


def annotated(log):
    """The shared log with every wire frame replaced by its message kind, so
    a test can read what was printed against what went out."""
    steps = []
    for kind, item in log:
        if kind == "printed":
            steps.append(("printed", item))
        else:
            for msg in decode([item]):
                steps.append(("wire", msg.get_type()))
    return steps


def printed_before(log, msg_type, occurrence=1):
    """Everything printed before the nth frame of msg_type went on the wire."""
    steps = annotated(log)
    seen = [i for i, (kind, value) in enumerate(steps)
            if kind == "wire" and value == msg_type]
    position = seen[occurrence - 1]
    return "".join(value for kind, value in steps[:position]
                   if kind == "printed")


def unlabelled_ms_readings(out):
    """Printed lines carrying an ms reading that is not labelled host-side.
    The unit is a number followed by " ms", matched as a suffix so an ms
    inside a printed path - a temp dir named tmpuox7msc0 - is not a
    reading to check (#104)."""
    return [line for line in out.splitlines()
            if re.search(r"\d ms\b", line) and "host-side" not in line]


class RecordingTerminal:
    """A terminal that records every move and write the renderer asks for,
    so the cells it was asked to rewrite are observable without parsing
    escape codes. The events list is the external trace; the grid is the
    screen those events leave behind.
    """

    def __init__(self, width=200, height=200):
        self.width = width
        self.height = height
        self.events = []
        self._grid = [[" "] * width for _ in range(height)]
        self._row = 0
        self._col = 0

    def clear(self):
        self.events.append(("clear",))
        self._grid = [[" "] * self.width for _ in range(self.height)]
        self._row = self._col = 0

    def move(self, row, col):
        self.events.append(("move", row, col))
        self._row = row
        self._col = col

    def write(self, text):
        self.events.append(("write", text))
        for char in text:
            if 0 <= self._row < self.height and 0 <= self._col < self.width:
                self._grid[self._row][self._col] = char
            self._col += 1

    def rows(self):
        return ["".join(row) for row in self._grid]

    def text(self):
        return "\n".join(row.rstrip() for row in self.rows()).rstrip("\n")

    def text_at(self, index):
        """The screen the events up to the given index left behind, without
        disturbing the live grid."""
        grid = [[" "] * self.width for _ in range(self.height)]
        row = col = 0
        for event in self.events[:index]:
            if event[0] == "clear":
                grid = [[" "] * self.width for _ in range(self.height)]
                row = col = 0
            elif event[0] == "move":
                row, col = event[1], event[2]
            else:
                for char in event[1]:
                    if 0 <= row < self.height and 0 <= col < self.width:
                        grid[row][col] = char
                    col += 1
        return "\n".join("".join(r).rstrip() for r in grid).rstrip("\n")


