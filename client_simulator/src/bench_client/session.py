"""The session seam: a run driven by inbound frames from a link plus a key
script, with no serial port and no terminal. The observable outputs are the
frames put on the wire, the event and metrics rows recorded, what the run
prints at exit - the census and the run summary - and the exit status. The
serial transport and the terminal renderer sit outside it.
"""
import sys
from collections import namedtuple

from bench_client import mavlink_military as mav
from bench_client.cadence import Cadence
from bench_client.catalogue import Catalogue
from bench_client.census import Census
from bench_client.clock import realtime_usec
from bench_client.controls import Controls
from bench_client.iface import NullInterface, REPORT_KINDS, ViewState, report_region
from bench_client.keymap import legend as key_legend
from bench_client.keymap import legend_rows, lookup
from bench_client.latency import Exchanges
from bench_client import operations as ops
from bench_client.recording import Recorder
from bench_client.streams import (REGION_TITLES, StreamRules, TOGGLE_INTERVAL_USEC,
                     interval_usec, next_rate, removal_command, rule_command)
from bench_client.timesync import Timesync, describe_estimate

DEFAULT_SYS_ID = 1
# MAV_COMP_ID_AUTOPILOT1, standing in for the flight computer. Not 0: the
# interface control document, step 3, answers a requester key carrying a 0
# with no status at all, so a Client naming itself 0 is indistinguishable
# from a request that never arrived.
DEFAULT_SESSION_ID = 1
DEFAULT_COMP_ID = mav.MAV_COMP_ID_AUTOPILOT1

# A key script step that presses nothing and lets the link deliver the next
# batch. The fake link separates batches with the same idle marker it uses on
# the wire; a live link reads on its own, so only scripted runs need it.
WAIT = None

# The header of the census block printed at exit, in the words the bench
# captures use for the same tally.
CENSUS_HEADER = "message kinds seen (count):"

# The outbound heartbeat cadence: HEARTBEAT runs both ways at 1 Hz, the
# device's half for its link-up view, this half for peers and gateways.
HEARTBEAT_INTERVAL_USEC = 1_000_000

# The reports that name a Payload and carry an Instance epoch: the two
# readings re-discovery watches.
DISCOVERY_WATCH_KINDS = frozenset(["PAYLOAD_INFO", "PAYLOAD_STATE"])

_Outcome = namedtuple(
    "Outcome", ("exit_status", "sent", "run_dir", "catalogue", "census",
                "frames_in", "device", "timesync"))


_PendingItem = namedtuple("PendingItem", ("acknowledged", "label"))


class PendingCommands:
    """The commands awaiting their COMMAND_ACK, in a queue per command
    number. Each item carries the command it waits on and the label that
    says what it is: a discovery request names itself, a Stream rule names
    the report kind - the message id the rule is about.
    """

    def __init__(self):
        self._queues = {}

    def queue(self, command, label):
        queue = self._queues.setdefault(command, [])
        queue.append(_PendingItem(command, label))

    def take(self, command):
        """The oldest pending item acknowledging that command, or None when
        nothing asked for it."""
        queue = self._queues.get(command)
        return queue.pop(0) if queue else None


class SessionResult(_Outcome):
    """What a run produced, as far as the session seam shows it."""

    @property
    def silent(self):
        """No frame at all came back over the Bench link - an unplugged cable,
        not a slow device."""
        return self.frames_in == 0


_ACK_RESULT = {
    0: "ACCEPTED",
    1: "TEMPORARILY_REJECTED",
    2: "DENIED",
    3: "UNSUPPORTED",
    4: "FAILED",
    5: "IN_PROGRESS",
}


def _announce_selection(log, controls):
    row = controls.selected()
    if row is None:
        log.write("no Function row discovered - a digit selects nothing\n")
        return
    catalogue_row = controls.catalogue.rows[row]
    log.write("selected payload %d function %d  %s  epoch %s\n" % (
        row[0], row[1], catalogue_row.display_label(),
        catalogue_row.instance_epoch))


def _ms(usec):
    return "%.1f" % (usec / 1000.0)


def summary_line(presses, exchanges, clock_sync, frames_in, device):
    """The one line a run ends on, whether it was driven by hand or by script:
    what the run did, whether the link answered at all, and the clock reading
    it finished with."""
    sent = len(exchanges.entries)
    parts = ["%d key press%s" % (presses, "" if presses == 1 else "es"),
             "%d operation%s sent" % (sent, "" if sent == 1 else "s")]
    if frames_in == 0:
        parts.append("nothing arrived on the Bench link")
    else:
        parts.append("%d frame%s seen from sys %d comp %d" % (
            frames_in, "" if frames_in == 1 else "s", device[0], device[1]))
        estimate = clock_sync.estimate
        parts.append("no clock offset yet" if estimate is None else (
            "clock offset %+.3f ms, bound +/- %.3f ms (host-side)"
            % (estimate.offset_usec / 1000.0, estimate.bound_usec / 1000.0)))
    return "run summary: %s" % ", ".join(parts)


def report_row(msg):
    """The Function row a report names, or None when the message does not
    name one - PAYLOAD_CATALOGUE_STATUS reports the manager, not a
    Function."""
    payload_id = getattr(msg, "payload_id", 0)
    return (payload_id, msg.function_id) if payload_id else None


def report_valid_usec(msg):
    """The validity period a report carried with it, in microseconds, or None
    when the message has no such field at all - PAYLOAD_INFO never does."""
    msec = getattr(msg, "valid_for_msec", None)
    return msec * 1000 if msec else None


def report_reading_usec(msg, estimate, arrived_usec):
    """The time a report is aged from. The client guide's section 9 obliges
    a Client to age reports from `observation_time_usec` on the
    instance-monotonic basis: with a clock estimate the observation time
    reads back onto the host clock through it. Without one there is nothing
    to convert by, and the age falls back to host arrival."""
    observed = getattr(msg, "observation_time_usec", None)
    if estimate is None or not observed:
        return arrived_usec
    return estimate.device_to_host(observed)


def announce(log, interface, line):
    """Say it in the commentary and put it in the exchange log - the pair
    every press prints before it sends and every status prints after."""
    log.write(line + "\n")
    interface.note_log(line)


def report_status(log, interface, exchanges, catalogue, msg, requester, clock):
    """Correlate one PAYLOAD_OPERATION_STATUS to the request it answers, time
    it on the host clock, adopt the Instance epoch it names, print it, and
    hand the line to the exchange log.
    A status naming another requester, or a request this Client never sent,
    is recorded and left alone - adoption is only for a status answering a
    request this Client sent, and a status carrying epoch 0 adopts nothing
    (the client guide's section 13 records the reading, with the probe half
    of the same clause answered by re-discovery).

    The acknowledgement and the stage reports are printed as two different
    things on purpose: the first status under a key is the acknowledgement the
    device answers inline, and every status after it is a stage report landing
    on the device's 100 ms tick.
    """
    exchange = exchanges.match(msg.session_id, msg.request_id,
                               (msg.requester_system_id,
                                msg.requester_component_id))
    if exchange is None:
        interface.note_log(
            "unmatched status: request %d %s %s from requester "
            "sys %d comp %d" % (
                msg.request_id, ops.stage_name(msg.stage),
                ops.result_name(msg.result), msg.requester_system_id,
                msg.requester_component_id))
        return
    note = exchanges.note_status(exchange, clock(), msg.stage, msg.result,
                                 msg.current_instance_epoch)
    heading = "%s request %d" % (note.exchange.operation,
                                 note.exchange.request_id)
    if note.owner is not None:
        reads = ("refusal caused by this Client: " if note.owner == "client"
                 else "refusal owed by the device: ")
        line = "%s%s %s %s" % (reads, heading, note.stage, note.result)
        if note.result == "STALE_INSTANCE" \
                and note.current_instance_epoch is not None:
            line += (" - the request named epoch %d, the Instance is epoch %d"
                     % (note.exchange.instance_epoch,
                        note.current_instance_epoch))
    elif note.ack:
        line = ("acknowledgement %s: %s  command to acknowledgement %s "
                "ms host-side" % (heading, note.stage,
                                  _ms(note.command_to_usec)))
    elif note.first_report:
        line = ("stage report %s: %s  command to first stage report %s "
                "ms host-side" % (heading, note.stage,
                                  _ms(note.command_to_usec)))
    else:
        line = ("stage report %s: %s  stage to stage %s ms host-side since "
                "%s" % (heading, note.stage, _ms(note.since_prev_usec),
                        note.previous_stage))
    announce(log, interface, line)
    row = catalogue.rows.get((msg.payload_id, msg.function_id))
    if row is not None and msg.current_instance_epoch \
            and row.instance_epoch != msg.current_instance_epoch:
        log.write("payload %d function %d epoch %s -> %d adopted from the "
                  "status answering request %d - the next press names it\n"
                  % (msg.payload_id, msg.function_id, row.instance_epoch,
                     msg.current_instance_epoch, exchange.request_id))
        row.instance_epoch = msg.current_instance_epoch


def run(link, keys=(), clock=None, out=None, run_dir=None,
        sys_id=DEFAULT_SYS_ID, comp_id=DEFAULT_COMP_ID, interface=None,
        observe=None, commentary=None, session_id=DEFAULT_SESSION_ID):
    """Drive one session and return what the run produced.

    observe is called after every step with the step, the frames put on the
    wire so far and the exchange log; a step that returns False stops the run
    and the exit status says so.

    out is where the exit report goes - the census, the run summary and where
    the records are. commentary is where the running print goes: the same
    stream unless a mode wants the one without the other, which is what a
    scripted run writing to a pipe does.
    """
    clock = clock or realtime_usec
    report = out or sys.stdout
    log = commentary if commentary is not None else report
    interface = interface if interface is not None else NullInterface()
    recorder = Recorder(run_dir, clock)
    mav_out = mav.MAVLink(None, srcSystem=sys_id, srcComponent=comp_id)
    parser = mav.MAVLink(None, srcSystem=sys_id, srcComponent=comp_id)
    # Refuse a garbled frame and carry on reading, rather than raising out of
    # the run and leaving the next good frame in a dirty buffer.
    parser.robust_parsing = True
    catalogue = Catalogue()
    census = Census()
    sent = []
    warned_kinds = set()
    # A live Bench link puts bytes on the wire that are not a frame - a CDC
    # backlog on open, a frame torn across two reads. The parser refuses them;
    # a refused chunk is recorded raw so a later re-decode can still read it,
    # and the run goes on rather than ending on one garbled frame.
    unread = {"bytes": 0, "refusals": 0, "warned": False}
    # Where the operator has left the state-rate ladder. None means no rung has
    # been pressed yet, so the first press offers the top of the ladder.
    state_rate_hz = [None]
    exchanges = Exchanges()
    rules = StreamRules()
    cadence = Cadence()
    requester = (sys_id, comp_id)
    # A run is one session. The live entry point draws an id this requester has
    # not used before; a test hands in the id its fake statuses carry.
    run_session_id = ops.new_session_id() if session_id is None else session_id
    clock_sync = Timesync(requester)
    # The address of the manager that answers, learned off the source of the
    # first inbound frame, so an operation names the Payload it is aimed at
    # instead of broadcasting. The (0, 0) fallback is a broadcast, which a
    # COMMAND_LONG and a TIMESYNC may go out on; an operation request or a
    # cancel may not - zero is invalid on their targets, so those presses
    # hold until this is known.
    device = [None]

    def send(msg, key=None):
        frame = msg.pack(mav_out)
        link.write(frame)
        sent.append(bytes(frame))
        recorder.event("tx", msg, frame, key=key)

    # COMMAND_ACK answers only the command number, so pending items stand
    # in a queue per command: an acknowledgement is attributed to the oldest
    # request of its own command, and a late acknowledgement of one command
    # is never read as another command's. A Stream rule's pending item
    # remembers the kind, which is the message id the rule names.
    pending = PendingCommands()
    metadata_state = "silent"

    def send_rule(command, kind, key=None):
        """One Stream rule command on the wire - install, removal or
        reinstall - held pending until the acknowledgement naming
        MAV_CMD_SET_MESSAGE_INTERVAL comes back for it."""
        pending.queue(mav.MAV_CMD_SET_MESSAGE_INTERVAL, kind)
        send(command, key=key)

    def note_stream_ack(kind, result):
        """One Stream rule command answered. A rule the device cannot
        schedule - the bench budget is 200 frames per second, six on the
        dropper row, and the rule table holds eight - is refused and changes
        nothing on the device, so the Client's own record goes back where it
        was and the panel follows the device instead of claiming a rule that
        never went on."""
        if result in ("ACCEPTED", "IN_PROGRESS"):
            return
        rules.refuse(kind)
        if result == "TEMPORARILY_REJECTED":
            # The guide's Command Results reads this one as capacity, not a
            # fault: the worst-case load of the schedule - the candidate
            # wildcard charged the row's maximum inventory - does not fit the
            # row's periodic budget, or the rule table is full (ICD §5).
            # Say so, so the operator reads arithmetic, not a dropped link.
            log.write("Stream rule %s refused: %s - the schedule's "
                      "worst-case load does not fit the bench link's "
                      "periodic budget, or the rule table is full - "
                      "nothing changed on the device\n" % (kind, result))
        else:
            log.write("Stream rule %s refused: %s - nothing changed on the "
                      "device\n" % (kind, result))
        title = REGION_TITLES.get(kind)
        if title is None:
            return  # the Function table shows the state rule row by row
        if rules.installed.get(kind) is None:
            interface.remove_region(title)
        else:
            interface.set_region(title, report_region(kind))

    def handle(msg, answered):
        nonlocal metadata_state
        kind = msg.get_type()
        now = clock()
        if (kind == "HEARTBEAT" and (msg.get_srcSystem(),
                                     msg.get_srcComponent()) == device[0]):
            interface.note_device_heartbeat(now)
        elif kind in REPORT_KINDS:
            cadence.note(kind, now)
            interface.note_report(
                kind, report_reading_usec(msg, clock_sync.estimate, now),
                row=report_row(msg), valid_usec=report_valid_usec(msg))
        if watching and kind in DISCOVERY_WATCH_KINDS:
            watch_for_change(msg)
        if kind == "PAYLOAD_INFO":
            # A report arriving while a re-discovery is in flight answers it,
            # except the frame that triggered the re-discovery itself.
            catalogue.note_info(
                msg, answered=answered or (
                    rediscovery is not None
                    and id(msg) != rediscovery["trigger"]))
        elif kind == "PAYLOAD_STATE":
            catalogue.note_state(msg)
        elif kind == "PAYLOAD_CATALOGUE_STATUS":
            catalogue.note_catalogue_status(msg)
            note_manager_epoch(msg)
        elif kind == "COMPONENT_METADATA":
            metadata_state = "answered"
        elif kind == "TIMESYNC":
            if clock_sync.accept(msg, clock()):
                log.write(describe_estimate(clock_sync.estimate))
                recorder.metric(clock_sync.estimate_row())
        elif kind == "PAYLOAD_OPERATION_STATUS":
            report_status(log, interface, exchanges, catalogue, msg,
                          requester, clock)
        elif kind == "COMMAND_ACK":
            item = pending.take(msg.command)
            if item is not None:
                result = _ACK_RESULT.get(msg.result, msg.result)
                if item.acknowledged == mav.MAV_CMD_REQUEST_MESSAGE:
                    if item.label == "component metadata" and result not in (
                            "ACCEPTED", "IN_PROGRESS"):
                        # A device without a component-metadata row (this
                        # one answers since #35): a refusal is reported,
                        # never fatal.
                        metadata_state = "refused"
                        log.write("component metadata: refused, COMMAND_ACK "
                                  "result=%s (tolerated, not fatal)\n"
                                  % result)
                elif item.acknowledged == mav.MAV_CMD_SET_MESSAGE_INTERVAL:
                    note_stream_ack(item.label, result)

    # Re-discovery. The catalogue is rebuilt from the wire when the device
    # changes under the Client: a Payload the catalogue never saw answers, an
    # Instance epoch moves, or the operator asks after plugging a different
    # payload in. The chain asked again is the half the Client can act on -
    # catalogue status, which carries the manager epoch, then PAYLOAD_INFO for
    # every Function, which is the authority on the rows.
    rediscovery = None
    watching = False
    seen_payloads = set()
    last_epoch = {}
    last_sequence = {}

    def request_discovery(cause, reads, key=None, trigger=None):
        nonlocal rediscovery
        log.write("re-discovery: %s\n" % reads)
        catalogue.reset()
        rediscovery = {"cause": cause, "answered": False, "batches": 0,
                       "trigger": id(trigger) if trigger is not None else 0}
        send(request_message(mav.MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
                             "catalogue status"), key=key)
        send(request_message(mav.MAVLINK_MSG_ID_PAYLOAD_INFO,
                             "payload info"), key=key)

    def finish_rediscovery():
        """The answers a re-discovery asked for have come back, or a second
        batch has gone by with nothing in it: say what the rebuilt catalogue
        landed on, and record it."""
        nonlocal rediscovery
        if rediscovery is None:
            return
        rediscovery["batches"] += 1
        if not (rediscovery["answered"] or rediscovery["batches"] >= 2):
            return
        cause = rediscovery["cause"]
        rediscovery = None
        catalogue.resolve_rung()
        controls.clamp()
        catalogue.print(log)
        _announce_selection(log, controls)
        recorder.metric({"metric": "re-discovery", "cause": cause,
                         "rung": catalogue.rung,
                         "function_count": len(catalogue.rows)})

    def watch_for_change(msg):
        """The two readings that rebuild the catalogue on their own, checked
        against what the Client held before the frame was folded in. A
        restarted report_sequence means a new Instance - guide obligation
        10 - so it moves the catalogue the same way an epoch move does."""
        nonlocal rediscovery
        payload_id = msg.payload_id
        row = (payload_id, msg.function_id)
        epoch = msg.instance_epoch
        previous_epoch = last_epoch.get(row)
        last_epoch[row] = epoch or previous_epoch
        sequence = getattr(msg, "report_sequence", None)
        previous_sequence = last_sequence.get(row) if sequence else None
        if sequence:
            last_sequence[row] = sequence
        if rediscovery is not None:
            return
        if previous_epoch and epoch and epoch != previous_epoch:
            request_discovery(
                "instance-epoch",
                "payload %d function %d Instance epoch moved %d -> %d"
                % (payload_id, msg.function_id, previous_epoch, epoch),
                trigger=msg)
        elif previous_sequence and sequence \
                and sequence < previous_sequence:
            request_discovery(
                "report-sequence",
                "payload %d function %d report_sequence restarted %d -> %d "
                "- a restarted sequence means a new Instance"
                % (payload_id, msg.function_id, previous_sequence, sequence),
                trigger=msg)
        elif payload_id not in seen_payloads:
            seen_payloads.add(payload_id)
            request_discovery("unseen-payload",
                              "payload %d answered and is not in the "
                              "catalogue" % payload_id, trigger=msg)

    # The manager epoch moves when the reporting manager restarts and not on
    # an instance-only restart, and a manager restart clears the device's
    # Stream rules, so the Client puts the ones it wants back on.
    manager_epoch = [None]

    def note_manager_epoch(msg):
        epoch = msg.manager_epoch
        previous = manager_epoch[0]
        manager_epoch[0] = epoch or previous
        if not epoch or previous is None or epoch == previous:
            return
        log.write("manager epoch moved %d -> %d - reinstalling %d Stream "
                  "rules\n" % (previous, epoch, len(rules.installed)))
        for rule in rules.reinstall_list():
            send_rule(rule_command(rule, target()), rule.kind)

    def note_unread(data, reason):
        """Take a run of bytes the parser could not read as a frame.

        The count and the raw bytes matter; the warning is said once so a
        broken link does not shout on every chunk."""
        unread["bytes"] += len(data)
        unread["refusals"] += 1
        if not unread["warned"]:
            unread["warned"] = True
            log.write("warning: unread bytes on the Bench link: %s\n" % reason)
        recorder.event("rx", frame=data, kind="UNREAD")

    def pump(answered=False):
        while True:
            chunk = link.read()
            if chunk is None:
                finish_rediscovery()
                return
            chunk = bytes(chunk)
            try:
                parsed = parser.parse_buffer(chunk) or []
            except mav.MAVError as exc:
                note_unread(chunk, exc)
                continue
            for msg in parsed:
                kind = msg.get_type()
                if kind == "BAD_DATA":
                    note_unread(bytes(msg.data), msg.reason)
                    continue
                if device[0] is None:
                    device[0] = (msg.get_srcSystem(), msg.get_srcComponent())
                if msg.get_msgbuf()[0] == mav.PROTOCOL_MARKER_V1 and \
                        kind not in warned_kinds:
                    warned_kinds.add(kind)
                    log.write("warning: %s arrived in older wire version "
                              "(MAVLink v1)\n" % kind)
                recorder.event("rx", msg, msg.get_msgbuf())
                census.note(kind)
                handle(msg, answered)

    def beat():
        return mav_out.heartbeat_encode(mav.MAV_TYPE_QUADROTOR,
                                        mav.MAV_AUTOPILOT_GENERIC, 0, 0,
                                        mav.MAV_STATE_ACTIVE)

    # The greeting beat opens the run; the loop keeps it at one hertz from
    # then on, timed on the injected clock - HEARTBEAT runs both ways at
    # 1 Hz (pattern deck 08-time), and this half exists for real peers.
    send(beat())
    last_beat = [clock()]
    # Whatever is already buffered greeted us on its own: PAYLOAD_INFO in
    # this drain is unsolicited, the rung-two evidence.
    pump()

    # Discovery, in the dialect's documented order: component metadata,
    # catalogue status, then PAYLOAD_INFO for all Functions. Every spare
    # goes out as zero: a NaN spare is refused with MAV_RESULT_DENIED.
    def request_message(msg_id, label):
        pending.queue(mav.MAV_CMD_REQUEST_MESSAGE, label)
        return mav_out.command_long_encode(
            0, 0, mav.MAV_CMD_REQUEST_MESSAGE, 0,
            float(msg_id), 0.0, 0.0, 0.0, 0.0, 0.0, 0.0)

    send(request_message(mav.MAVLINK_MSG_ID_COMPONENT_METADATA,
                         "component metadata"))
    send(request_message(mav.MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
                         "catalogue status"))
    send(request_message(mav.MAVLINK_MSG_ID_PAYLOAD_INFO, "payload info"))
    pump(answered=True)

    catalogue.resolve_rung()
    seen_payloads.update(payload_id for payload_id, _function
                         in catalogue.rows)
    last_epoch.update({(row.payload_id, row.function_id): row.instance_epoch
                       for row in catalogue.rows.values()})
    watching = True
    catalogue.print(log)
    controls = Controls(catalogue)
    _announce_selection(log, controls)
    log.write(key_legend())
    recorder.metric({
        "metric": "discovery",
        "rung": catalogue.rung,
        "metadata": metadata_state,
        "descriptor_revision": catalogue.descriptor_revision,
        "catalogue_state": catalogue.catalogue_state,
        "function_count": len(catalogue.rows),
    })

    def views():
        return ViewState(catalogue, controls, exchanges, device[0], rules,
                         cadence)

    # The first draw always happens: the screen goes up before the first
    # key, whether or not any key ever comes. The key legend goes up with
    # it - the commentary print above gets cleared by this draw, so the
    # legend earns a region of its own and stays on screen (story 51).
    interface.set_region("keys", legend_rows(), soft=True)
    interface.tick(views(), force=True)

    def target():
        return device[0] or (0, 0)

    def ask_timesync(kind, key=None):
        send(clock_sync.request(target(), clock(), kind), key=key)

    def press_timesync(key):
        """Print the marker that is about to go out, then ask for the clock."""
        request = clock_sync.request(target(), clock(), Timesync.KEY)
        log.write("send TIMESYNC request marker %d\n" % request.ts1)
        send(request, key=key)

    def press_state_rate(key):
        """Print the rung of the rate ladder about to go out, then put one
        Stream rule on the wire. The ladder is why there is no numeric entry:
        one press, one rule, no line editor.

        The cycle is the operator's, not the device's: a rung the bench refuses
        is reported and the ladder moves on all the same, so a link that will
        not take 50 hertz can still be cycled down to one it will."""
        rate = next_rate(state_rate_hz[0])
        state_rate_hz[0] = rate
        interval = interval_usec(rate)
        log.write("set state Stream rule to %d Hz  interval %d us\n"
                  % (rate, interval))
        rule = rules.install("PAYLOAD_STATE", interval)
        send_rule(rule_command(rule, target()), "PAYLOAD_STATE", key)

    def press_report_toggle(key, kind):
        """Print the kind and its interval, then install or remove that
        kind's own Stream rule and add or remove its own region. Nothing else
        moves: the exchange log absorbs the rows."""
        if kind is None:
            log.write("report-kind toggle %s is not assigned\n" % key)
            return
        existing = rules.installed.get(kind)
        if existing is None:
            log.write("send Stream rule %s  interval %d us\n"
                      % (kind, TOGGLE_INTERVAL_USEC))
            rule = rules.install(kind, TOGGLE_INTERVAL_USEC)
            interface.set_region(REGION_TITLES[kind], report_region(kind))
            send_rule(rule_command(rule, target()), kind, key)
            return
        log.write("remove Stream rule %s  interval -1\n" % kind)
        rules.remove(kind)
        interface.remove_region(REGION_TITLES[kind])
        send_rule(removal_command(existing, target()), kind, key)

    def press_rediscover(key):
        """Rebuild the catalogue from the wire after a different payload has
        been plugged in."""
        request_discovery("key", "asked by hand - rebuilding the catalogue "
                                 "from the wire", key=key)

    def press_operation(key, operation, payload_id=None, epoch=None):
        """Print what is about to go out, then put one request on the wire.

        Zero is invalid on both operation target fields, so while the
        Bench link has named no device the press is held and the reason
        printed - a zero target never goes out on a request or a cancel.
        """
        if device[0] is None:
            log.write("%s held - the Bench link has not answered yet - no "
                      "device sys/comp to name\n" % operation)
            return
        row = controls.selected()
        if row is None:
            log.write("%s: nothing selected - press a digit first\n"
                      % operation)
            return
        payload_id = row[0] if payload_id is None else payload_id
        if epoch is None:
            epoch = catalogue.rows[row].instance_epoch or 0
        # A re-press of the request the device only TEMPORARILY_REJECTED is
        # that request again, not a new one: it goes out under the same key.
        retry = exchanges.same_key_retry(operation, payload_id, row[1], epoch)
        exchange = exchanges.begin(operation, payload_id, row[1], epoch,
                                   clock(), run_session_id, requester,
                                   request_id=None if retry is None
                                   else retry.request_id)
        announce(log, interface,
                 "%s %s payload %d function %d epoch %d request %d"
                 % ("resend" if retry else "send", operation, payload_id,
                    row[1], epoch, exchange.request_id))
        basis, stamp = clock_sync.stamp_request(
            exchange.command_usec, stop=operation in ops.STOPS)
        send(ops.operation_request(
            exchange.request_id, operation, payload_id, row[1], epoch,
            catalogue.descriptor_revision or 0, target(), requester,
            stamp, session_id=exchange.session_id, time_basis=basis), key=key)
        controls.remember_operation(row, operation)

    def press_deliberate(key, kind):
        """Replay the last operation on the selected row with one deliberate
        defect, so a refusal can be witnessed on the wire."""
        row = controls.selected()
        operation = controls.last_ops(row) if row is not None else None
        press_operation(key, operation or "ARM",
                        payload_id=ops.IMPOSSIBLE_PAYLOAD_ID
                        if kind == "impossible-target" else None,
                        epoch=0 if kind == "stale-epoch" else None)

    def press_cancel(key):
        exchange = exchanges.running()
        if exchange is None:
            log.write("CANCEL: no request running\n")
            return
        if device[0] is None:
            log.write("CANCEL held - the Bench link has not answered yet "
                      "- no device sys/comp to name\n")
            return
        announce(log, interface,
                 "send CANCEL payload %d function %d request %d"
                 % (exchange.payload_id, exchange.function_id,
                    exchange.request_id))
        # A cancel keeps the instance-monotonic basis whatever the estimate
        # looks like: UNKNOWN is invalid on a cancel.
        _, stamp = clock_sync.stamp_request(clock())
        send(ops.operation_cancel(exchange.request_id, exchange.payload_id,
                                  exchange.function_id, target(), requester,
                                  stamp, exchange.session_id), key=key)

    # The clock burst goes out before the operator can press anything, so the
    # run holds an offset with its bound before its first operation. Its
    # answers land in the next batch the link delivers.
    log.write("clock: sending %d TIMESYNC requests\n" % clock_sync.burst)
    for _ in range(clock_sync.burst):
        ask_timesync(Timesync.BURST)

    exit_status = 0
    presses = 0
    for key in keys:
        if key is WAIT:
            pump()
            interface.tick(views())
        else:
            presses += 1
            action = lookup(key)
            if action is None:
                log.write("key '%s' is not mapped yet\n" % key)
            elif action.kind == "quit":
                break
            elif action.kind == "select":
                if controls.select_row(action.operand):
                    _announce_selection(log, controls)
                else:
                    log.write("no Function %d - the table has %d rows\n" % (
                        action.operand, len(controls.rows())))
            elif action.kind == "cycle-payload":
                if controls.cycle_payload():
                    _announce_selection(log, controls)
                else:
                    log.write("one Payload answered - nothing to cycle\n")
            elif action.kind == "operation":
                press_operation(key, action.operand)
            elif action.kind == "cancel":
                press_cancel(key)
            elif action.kind in ("stale-epoch", "impossible-target"):
                press_deliberate(key, action.kind)
            elif action.kind == "freeze":
                if interface.toggle_freeze():
                    log.write("display frozen - the recording keeps "
                              "running\n")
                else:
                    log.write("display running again\n")
            elif action.kind == "timesync":
                press_timesync(key)
            elif action.kind == "state-rate":
                press_state_rate(key)
            elif action.kind == "re-discover":
                press_rediscover(key)
            elif action.kind == "report-toggle":
                press_report_toggle(key, action.operand)
            pump()
            # A press always shows: the operator sees the effect of the key
            # at once, whatever the report rate is doing to the coalescer.
            interface.tick(views(), force=True)
        # The re-estimate rides the step: the first step past the interval asks
        # again, so drift shows up rather than being assumed away. It follows
        # the press redraw, which shows the key that was just read.
        if clock_sync.due(clock()):
            ask_timesync(Timesync.INTERVAL)
        # The heartbeat rides the step too - the loop's own timeout is its
        # clock - so a held-open run never goes silent to a real peer.
        now = clock()
        if now - last_beat[0] >= HEARTBEAT_INTERVAL_USEC:
            send(beat())
            last_beat[0] = now
        if observe is not None and observe(key, sent, exchanges) is False:
            exit_status = 1
            break

    # The device holds eight Stream rules and refuses rather than evicting, and
    # only a manager restart clears them: rules left behind by the last run are
    # the next run's unexplained refusals.
    for kind in list(rules.installed):
        log.write("remove Stream rule %s before leaving the Bench link\n"
                  % kind)
        send_rule(removal_command(rules.installed[kind], target()), kind)

    for row in exchanges.rows():
        recorder.metric(row)
    for kind in cadence.kinds():
        recorder.metric(cadence.row(kind, rules.interval_usec(kind)))
    cadence_row = clock_sync.cadence_row()
    if cadence_row is not None:
        recorder.metric(cadence_row)
    for kind, count in sorted(census.counts().items()):
        recorder.metric({"metric": "census", "kind": kind, "count": count})
    recorder.metric({"metric": "unread_bytes", "bytes": unread["bytes"],
                     "refusals": unread["refusals"]})
    if clock_sync.estimate is None:
        log.write("no clock offset yet - no TIMESYNC answer came back\n")
    for exchange in exchanges.unanswered():
        log.write("no report yet for %s request %d - the request may have "
                  "been lost\n" % (exchange.operation, exchange.request_id))
    report.write("%s\n" % CENSUS_HEADER)
    for line in census.lines():
        report.write("%s\n" % line)
    if unread["refusals"]:
        report.write("unread bytes: %d in %d refusals\n"
                     % (unread["bytes"], unread["refusals"]))
    frames_in = census.total()
    report.write("%s\n" % summary_line(presses, exchanges, clock_sync,
                                       frames_in, device[0]))
    report.write("records: %s\n" % recorder.path)

    recorder.close()
    return SessionResult(exit_status=exit_status, sent=sent,
                         run_dir=recorder.path, catalogue=catalogue,
                         census=census, frames_in=frames_in,
                         device=device[0], timesync=clock_sync)
