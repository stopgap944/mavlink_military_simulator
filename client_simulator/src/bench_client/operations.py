"""Payload operations on the wire.

An operation rides PAYLOAD_OPERATION_REQUEST and is answered by
PAYLOAD_OPERATION_CANCEL's sibling PAYLOAD_OPERATION_STATUS - never
COMMAND_ACK - so a status is matched to its request on requester
system/comp plus session_id plus request_id.

A refusal is read as the Client's or the device's by the check that produced
it, following the fixed gate order in the interface control document
(section 7) and the client guide's refusal list (section 6):

  * the target check and the Instance check read only fields this Client
    wrote in its own request - a payload_id or function_id that names nothing
    and an instance_epoch of 0 or of a dead Instance;
  * the recorded-profile check reads this Client's held descriptor_revision;
  * the Activation precondition reads the arming the Client is itself being
    reported in PAYLOAD_STATE, so an unarmed activation is the Client's too;
  * everything else is device state the Client cannot see coming in its own
    request - the fault and inhibit gates, availability, the link budget
    behind TEMPORARILY_REJECTED, which requester holds control, cancellation
    bounds - so the device owes it.

WRONG_STATE carries one caveat: the interface control document also lets it
answer a spent resource pool, which a Client sees only if it has the
PAYLOAD_RESOURCE report kind switched on. That is written up as a finding
rather than worked around.
"""
import random

from bench_client import mavlink_military as mav

OPERATIONS = {
    "ARM": mav.PAYLOAD_OPERATION_ARM,
    "ACTIVATE": mav.PAYLOAD_OPERATION_ACTIVATE,
    "DEACTIVATE": mav.PAYLOAD_OPERATION_DEACTIVATE,
    "DISARM": mav.PAYLOAD_OPERATION_DISARM,
}

# The protocol's definition of a stop: a generic DISARM or DEACTIVATE. A
# stop is what may go out on the UNKNOWN basis when the requester holds no
# clock estimate.
STOPS = frozenset(["DISARM", "DEACTIVATE"])

def new_session_id():
    """A session id this requester has not used before.

    The dialect asks for a value taken from a source that differs between
    starts, never from a generator seeded the same way every time, and 0 is
    invalid. A fixed id makes a second run against a device that is still
    recording the first answer `UNKNOWN` + `DUPLICATE` and execute nothing.
    """
    return random.SystemRandom().randrange(1, 2 ** 32)
VALID_FOR_MSEC = 1000

# Payload 0 names no Payload, which is what the deliberate impossible key
# sends. The manager refuses it INVALID_TARGET before it reads the epoch.
IMPOSSIBLE_PAYLOAD_ID = 0

FINAL_STAGES = frozenset([
    mav.PAYLOAD_OPERATION_STAGE_COMPLETED,
    mav.PAYLOAD_OPERATION_STAGE_REJECTED,
    mav.PAYLOAD_OPERATION_STAGE_FAILED,
    mav.PAYLOAD_OPERATION_STAGE_CANCELLED,
])

# Results that are not refusals: a stage in progress, a run that finished as
# declared, and the endings the stage table pairs with a stage rather than a
# refusal - CANCELLED and PREEMPTED ride stage CANCELLED (a stop that ended
# the run, whoever sent it), DUPLICATE rides stage UNKNOWN (the manager
# already holds the recorded outcome of that key). None of them is a
# refusal; stage CANCELLED carries no other result and stage UNKNOWN
# carries only UNKNOWN beside this one.
NOT_A_REFUSAL = frozenset([
    mav.PAYLOAD_OPERATION_RESULT_UNKNOWN,
    mav.PAYLOAD_OPERATION_RESULT_SUCCESS,
    mav.PAYLOAD_OPERATION_RESULT_CANCELLED,
    mav.PAYLOAD_OPERATION_RESULT_PREEMPTED,
    mav.PAYLOAD_OPERATION_RESULT_DUPLICATE,
])

CLIENT_CAUSED = frozenset([
    mav.PAYLOAD_OPERATION_RESULT_STALE_INSTANCE,
    mav.PAYLOAD_OPERATION_RESULT_INVALID_TARGET,
    mav.PAYLOAD_OPERATION_RESULT_WRONG_STATE,
    mav.PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH,
    mav.PAYLOAD_OPERATION_RESULT_INVALID_INPUT,
    mav.PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION,
])

CLIENT_CAUSED_READS_AS = "client"
DEVICE_OWED_READS_AS = "device"


def _names(prefix):
    return {getattr(mav, name): name[len(prefix):]
            for name in dir(mav) if name.startswith(prefix)}


STAGES = _names("PAYLOAD_OPERATION_STAGE_")
RESULTS = _names("PAYLOAD_OPERATION_RESULT_")
OPERATION_NAMES = {code: name for name, code in OPERATIONS.items()}


def operation_name(code):
    return OPERATION_NAMES.get(code, "operation %d" % code)


def stage_name(code):
    return STAGES.get(code, "stage %d" % code)


def result_name(code):
    return RESULTS.get(code, "result %d" % code)


def is_final_stage(stage):
    return stage in FINAL_STAGES


def refusal_owner(result):
    """Who owes the refusal: this Client, the device, or nobody."""
    if result in NOT_A_REFUSAL:
        return None
    if result in CLIENT_CAUSED:
        return CLIENT_CAUSED_READS_AS
    return DEVICE_OWED_READS_AS


def operation_request(request_id, operation, payload_id, function_id,
                      instance_epoch, descriptor_revision, target, requester,
                      request_usec, session_id=None,
                      time_basis=mav.PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC):
    """One generic operation: every profile field and every input byte zero."""
    session_id = new_session_id() if session_id is None else session_id
    return mav.MAVLink_payload_operation_request_message(
        request_time_usec=request_usec,
        instance_epoch=instance_epoch,
        request_id=request_id,
        session_id=session_id,
        valid_for_msec=VALID_FOR_MSEC,
        descriptor_revision=descriptor_revision,
        payload_id=payload_id,
        function_id=function_id,
        profile_version=0, action_id=0, property_id=0, binding_id=0,
        input_len=0,
        target_system=target[0], target_component=target[1],
        requester_system_id=requester[0],
        requester_component_id=requester[1],
        time_basis=time_basis,
        operation=OPERATIONS[operation],
        input=[0] * 64)


def operation_cancel(request_id, payload_id, function_id, target, requester,
                     request_usec, session_id=None):
    session_id = new_session_id() if session_id is None else session_id
    return mav.MAVLink_payload_operation_cancel_message(
        request_time_usec=request_usec,
        request_id=request_id,
        session_id=session_id,
        valid_for_msec=VALID_FOR_MSEC,
        payload_id=payload_id,
        function_id=function_id,
        target_system=target[0], target_component=target[1],
        requester_system_id=requester[0],
        requester_component_id=requester[1],
        time_basis=mav.PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC)
