"""Wire helpers for the session-seam tests: pack device-side frames and
decode what the session put on the wire. Not a test module itself.
"""
import mavlink_military as mav

DEV_SYS, DEV_COMP = 2, 190


def device_link(inbound=None):
    from transport import FakeLink
    return FakeLink(inbound)


def from_device(msg, v1=False):
    """Pack a message as the device (sys 2, comp 190) would put it;
    v1=True packs on the older wire version.
    """
    dev = mav.MAVLink(None, srcSystem=DEV_SYS, srcComponent=DEV_COMP)
    return bytes(msg.pack(dev, force_mavlink1=v1))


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
                  report_sequence=1):
    return mav.MAVLink_payload_state_message(
        observation_time_usec=1000, instance_epoch=instance_epoch,
        report_sequence=report_sequence, valid_for_msec=1000,
        time_uncertainty_usec=0, payload_id=payload_id,
        function_id=function_id, original_system_id=DEV_SYS,
        original_component_id=DEV_COMP, time_basis=51, availability=0,
        activation_state=0, health=0, data_quality=0, change_source=0,
        change_requester_system_id=0, change_requester_component_id=0,
        self_activation=0)


def command_ack(command, result):
    return mav.MAVLink_command_ack_message(
        command=command, result=result, progress=0, result_param2=0,
        target_system=1, target_component=0)


def heartbeat():
    return mav.MAVLink_heartbeat_message(
        type=0, autopilot=8, base_mode=0, custom_mode=0,
        system_status=4, mavlink_version=3)
