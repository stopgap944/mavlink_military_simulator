#!/usr/bin/env python3
"""Emit the paginated communication-patterns deck.

Run:  python3 docs/communication-patterns/build_deck.py
Field and enum tables are read from the pinned dialect, not typed by hand, so a
dialect bump moves the tables instead of falsifying them.
"""
import os
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
MIL = os.path.join(ROOT, "deps", "mavlink-military", "military.xml")
COMMON = os.path.join(ROOT, "deps", "mavlink", "message_definitions", "v1.0", "common.xml")

W, XC, XM = 1000, 210, 790
Y0, DY = 64, 96

SPINE = ["observation_time_usec", "instance_epoch", "report_sequence", "valid_for_msec",
         "time_uncertainty_usec", "original_system_id", "original_component_id", "time_basis"]


def load(path):
    if not os.path.exists(path):
        return {}, {}
    root = ET.parse(path).getroot()
    msgs = {}
    for m in root.findall(".//message"):
        msgs[m.get("name")] = (m.get("id"), [(f.get("name"), f.get("type"), f.get("enum"))
                                             for f in m.findall("field")])
    enums = {}
    for e in root.findall(".//enum"):
        vals = []
        for ent in e.findall("entry"):
            nm = ent.get("name")
            pre = e.get("name") + "_"
            vals.append((nm[len(pre):] if nm.startswith(pre) else nm, ent.get("value")))
        enums[e.get("name")] = vals
    return msgs, enums


MSGS, ENUMS = load(MIL)
CMSGS, CENUMS = load(COMMON)
for k, v in CMSGS.items():
    MSGS.setdefault(k, v)


def anatomy(name, show=None, hide=(), note_for=None, keep=()):
    """A field grid for one message, straight from the dialect."""
    if name not in MSGS:
        return f'<p class="warn">{name}: not found in the pinned dialect.</p>'
    mid, fields = MSGS[name]
    rows = []
    pick = show if show is not None else [f[0] for f in fields]
    for fname, ftype, enum in fields:
        if fname not in pick or fname in hide:
            continue
        if enum:
            n = len(ENUMS.get(enum, []))
            short = enum[8:] if enum.startswith("PAYLOAD_") and not keep else enum
            ecell = (f'<span class="chip">{short}' + (f"<em>{n}</em>" if n else "") + "</span>")
            if note_for and enum in note_for:
                ecell += f'<span class="xref">{note_for[enum]}</span>'
        else:
            ecell = '<span class="chip none"></span>'
        rows.append(f'<div class="arow"><code>{fname}</code><i>{ftype}</i>{ecell}</div>')
    half = -(-len(rows) // 2)
    return (f'<h2 class="blockttl">{name} <span class="id">id {mid} &middot; '
            f'{len(rows)} of {len(fields)} fields shown</span></h2>'
            '<div class="ahead"><span>Field</span><span>On the wire</span><span>Enum carried</span></div>'
            '<div class="anatgrid">' + "".join(rows) + "</div>")


def enum_list(*names):
    out = []
    for n in names:
        vals = ENUMS.get(n, [])
        chips = " ".join(f'<span class="chip">{v}<i>{val}</i></span>' for v, val in vals)
        out.append(f'<div class="enumrow"><h3><code>{n}</code>'
                   f'<span class="cnt">{len(vals)} values</span></h3><div class="chips">{chips}</div></div>')
    return '<div class="enums">' + "".join(out) + "</div>"


def seq_svg(items):
    rows, y = [], Y0
    for kind, a, b, c in items:
        if kind == "note":
            for i, line in enumerate(b):
                anchor = "start" if a == "c" else "end"
                tx = XC + 16 if a == "c" else XM - 16
                rows.append(f'<text class="note" x="{tx}" y="{y + i * 17}" '
                            f'text-anchor="{anchor}">{line}</text>')
            y += DY
            continue
        x1, x2 = (XC, XM) if a == "r" else (XM, XC)
        mid = (XC + XM) / 2
        sub = (f'<text class="sub" x="{mid}" y="{y + 20}" text-anchor="middle">{c}</text>'
               if c else "")
        rows.append(f'<line class="wire" x1="{x1}" y1="{y}" x2="{x2}" y2="{y}" '
                    f'marker-end="url(#arr)"/>'
                    f'<text class="msglbl" x="{mid}" y="{y - 12}" text-anchor="middle">{b}</text>{sub}')
        y += DY
    h = y + 12
    return f'''<svg class="seq" viewBox="0 0 {W} {h}" role="img">
  <defs><marker id="arr" markerWidth="9" markerHeight="9" refX="8.5" refY="4.5" orient="auto">
  <path d="M0,0 L9,4.5 L0,9 z"/></marker></defs>
  <line class="lifeline" x1="{XC}" y1="34" x2="{XC}" y2="{h - 8}"/>
  <line class="lifeline" x1="{XM}" y1="34" x2="{XM}" y2="{h - 8}"/>
  <text class="lane c" x="{XC}" y="20" text-anchor="middle">Client</text>
  <text class="lane m" x="{XM}" y="20" text-anchor="middle">Payload Manager</text>
  {"".join(rows)}
</svg>'''


def bullets(*items, title=None):
    h = f'<h2 class="blockttl">{title}</h2>' if title else ""
    return h + '<ul class="notes">' + "".join(f"<li>{i}</li>" for i in items) + "</ul>"


def table(head, rows, cols=None):
    cg = (f'<colgroup>{"".join(f"<col style=\'width:{w}\'>" for w in cols)}</colgroup>'
          if cols else "")
    return ('<table class="data">' + cg + "<thead><tr>" +
            "".join(f"<th>{h}</th>" for h in head) + "</tr></thead><tbody>" +
            "".join("<tr>" + "".join(f"<td>{c}</td>" for c in r) + "</tr>" for r in rows) +
            "</tbody></table>")


def param_table(rows):
    return ('<table class="data params"><colgroup><col style="width:9%"><col style="width:34%">'
            '<col style="width:34%"><col style="width:23%"></colgroup><thead><tr>'
            '<th>Param</th><th>REQUEST_MESSAGE <span class="id">512</span></th>'
            '<th>SET_MESSAGE_INTERVAL <span class="id">511</span></th><th>Note</th></tr></thead><tbody>'
            + "".join("<tr>" + "".join(f"<td>{c}</td>" for c in r) + "</tr>" for r in rows)
            + "</tbody></table>")

# ------------------------------------------------------------------- pages
PAGES = [
    ("index", "cover", "Payload Manager &#8646; Client",
     "How the two components talk on one serial link", "cover"),
    ("01-query", "flow", "One-shot query",
     "Ask for one report of one named message, and get an acknowledgement either way", "query"),
    ("02-stream", "flow", "Stream rule",
     "Ask once, get it forever, until you take it away", "stream"),
    ("03-capacity", "flow", "Link capacity",
     "When the schedule will not fit, the Manager suspends a rule - and it says so", "capacity"),
    ("04-operation", "flow", "Operation",
     "Do something to a Function, then follow it to an end", "operation"),
    ("05-results", "flow", "The results a Client must handle",
     "The eight endings this device gives, and what you do for each one", "operation"),
    ("06-cancel", "flow", "Cancellation",
     "Take back a request that is still running - if that Function allows it", "cancel"),
    ("07-unsolicited", "flow", "Reports the Client never asked for",
     "The device reports what changed, and names the cause", "stream"),
    ("08-time", "flow", "Time, and which epoch means what",
     "Two epoch counters that are easy to confuse, and one probe that tells them apart", "clock"),
    ("09-silence", "flow", "The deliberate silences",
     "Some requests get no answer at all - and some must not get one", "clock"),
    ("10-command", "anatomy", "What sits in a command's seven parameters",
     "The two commands that set up every report, and the acknowledgement that answers them", "query"),
    ("11-op-request", "anatomy", "What a Client sends to act on a Function",
     "The operation request, and the cancellation that follows one", "operation"),
    ("12-op-status", "anatomy", "The one message that answers an operation",
     "The fields a Client reads, in the groups it reads them in", "operation"),
    ("13-state", "anatomy", "PAYLOAD_STATE, the main report a Client reads",
     "Eighteen fields, six of them enums, one per question a status panel asks", "stream"),
    ("14-reports", "anatomy", "The other four reports",
     "One shared spine, then only what each message adds", "stream"),
    ("15-enums", "anatomy", "The enum values behind those fields",
     "What the numbers actually mean, for the six a Client reads constantly", "clock"),
    ("16-method", "evidence", "How the bench proves a claim",
     "What a capture is, what a claim is, and what a line in a log tells you", "clock"),
    ("17-proven", "evidence", "What the bench proved, and where",
     "Every pattern in this deck, and the capture that witnesses it", "clock"),
]
SLUGS = [p[0] for p in PAGES]
TITLES = {p[0]: p[2] for p in PAGES}
TONE = {"cover": "cover", "query": "query", "stream": "stream", "capacity": "capacity",
        "operation": "operation", "cancel": "cancel", "clock": "clock", "table": "clock"}

BODIES = {}

BODIES["index"] = f'''
<div class="map">
  <div class="mapcol"><h2 class="blockttl">The Client asks <span class="id">pages 1-9</span></h2>
    <ol class="shapes">
      <li><a href="01-query.html"><b>One-shot query</b><span>one report, then an ACK</span></a></li>
      <li><a href="02-stream.html"><b>Stream rule</b><span>set an interval, or remove it</span></a></li>
      <li><a href="04-operation.html"><b>Operation</b><span>ARM, ACTIVATE, DEACTIVATE, DISARM</span></a></li>
      <li><a href="06-cancel.html"><b>Cancellation</b><span>take back a running request</span></a></li>
    </ol>
  </div>
  <div class="mapcol"><h2 class="blockttl">The Manager sends <span class="id">pages 3, 7, 8</span></h2>
    <ol class="shapes">
      <li><a href="07-unsolicited.html"><b>Reports</b><span>scheduled, or pushed when something changes</span></a></li>
      <li><a href="03-capacity.html"><b>Status texts</b><span>a rule suspended, a rule resumed</span></a></li>
      <li><a href="08-time.html"><b>Time and liveness</b><span>TIMESYNC, HEARTBEAT, epochs</span></a></li>
    </ol>
  </div>
</div>
<h2 class="blockttl">Then</h2>
<p class="plain">Pages 10-15 open each message and list the fields and enums it carries.
Pages 16-17 say how the bench proved each pattern.</p>
{bullets(
    "<b>Two MAVLink systems, not one.</b> A <em>system</em> id names a device on the bus. A "
    "<em>component</em> id names a subsystem inside that device. So the payload is its own device here, "
    "<code>sys 2 comp 190</code>, and the Client belongs to the flight system, <code>sys 1</code>. That is "
    "why several payload managers can share one link and each one keeps its own address.",
    "The split is this firmware's configuration, not a protocol rule - the protocol only asks that a "
    "Payload Manager be addressable by system and component. Nothing in the patterns depends on the number 2.",
    "The device polls its link and advances its ladder on a <b>100 ms tick</b>. That puts the ceiling on "
    "any rate a Client installs at about <b>10 Hz per Function</b>.",
    title="Three things worth knowing first")}
'''

BODIES["01-query"] = seq_svg([
    ("msg", "r", "MAV_CMD_REQUEST_MESSAGE", "command 512 &middot; the message wanted sits in parameter 1"),
    ("msg", "l", "PAYLOAD_STATE", "the message the Client named &middot; one frame per matching record"),
    ("msg", "l", "COMMAND_ACK", "confirms the Manager accepted the request &mdash; not that it delivered a report"),
]) + bullets(
    "<b>Ask for any one reportable message</b>: <code>PAYLOAD_STATE</code>, "
    "<code>PAYLOAD_INFO</code>, <code>PAYLOAD_RESOURCE</code>, <code>PAYLOAD_INHIBIT</code>, "
    "<code>PAYLOAD_MEASUREMENT</code>, <code>PAYLOAD_CATALOGUE_STATUS</code>. The Manager takes no query "
    "for an operation message: that belongs to a request, not to a schedule.",
    "<b>Why the report arrives first:</b> the Manager produces the report as it handles the command and "
    "sends the acknowledgement afterwards. The order carries no contract. An accepted command confirms "
    "only the request or the rule, never the delivery of a report. Match the report by its own fields, "
    "and do not treat the ACK as the last frame of a batch.",
    "Selectors sit in fixed parameters: <b>1</b> message id, <b>2</b> payload, <b>3</b> function, "
    "<b>4</b> record. Parameters <b>5</b> and <b>6</b> must be <b>zero</b>, and <b>7</b> is the response "
    "target, also zero. A spare left at <code>NaN</code> must hold zero, so the Manager answers "
    "<code>DENIED</code> with no report.",
    "The Manager answers <code>FAILED</code> for a selector that names nothing. "
    "<code>PAYLOAD_CATALOGUE_STATUS</code> is the "
    "exception - it carries its correlation key in parameters 4 and 5.",
)

BODIES["02-stream"] = seq_svg([
    ("msg", "r", "MAV_CMD_SET_MESSAGE_INTERVAL", "command 511 &middot; interval in parameter 2"),
    ("msg", "l", "COMMAND_ACK", "ACCEPTED &middot; TEMPORARILY_REJECTED &middot; DENIED"),
    ("msg", "l", "PAYLOAD_STATE", "then scheduled, on the Manager's own clock"),
    ("msg", "l", "PAYLOAD_STATE", "again, on each interval"),
]) + bullets(
    "<code>-1</code> removes the rule. <code>0</code> restores the default interval from the configuration "
    "for that message.",
    "Rules belong to the <b>output path</b>, not to the Client that installed them. Everyone on that path "
    "receives them, so a stream is not a private subscription and it is not access control.",
    "Overlapping rules on one Function collapse to a single schedule. They do not each keep their own copy.",
    "The Manager refuses an install that will not fit inside the link budget, and it changes nothing. It "
    "never quietly trims the existing schedule to make room.",
)

BODIES["03-capacity"] = seq_svg([
    ("msg", "r", "MAV_CMD_SET_MESSAGE_INTERVAL", "the install that tips the budget over"),
    ("msg", "l", "COMMAND_ACK", "ACCEPTED"),
    ("msg", "l", "STATUSTEXT", 'WARNING &middot; "payload stream rule suspended"'),
    ("msg", "r", "MAV_CMD_SET_MESSAGE_INTERVAL", "-1: make room again"),
    ("msg", "l", "STATUSTEXT", 'INFO &middot; "payload stream rule resumed"'),
]) + bullets(
    "These are the <b>only</b> status texts the Manager emits. It sends at most one a second, so a rule "
    "that flaps across the bound cannot flood the link.",
    "A status text carries <b>no correlation key</b>, because capacity belongs to the output path. The "
    "notice can arrive in the same batch as the <code>COMMAND_ACK</code> of the command that caused it.",
    "On the bench the suspended Function went dark for <b>3.508 s</b> while the other two kept their "
    "schedule, then returned at its configured default.",
    "The Manager draws one-shot replies only from the spare capacity the schedule leaves over, never from "
    "the reserve.",
)

BODIES["04-operation"] = seq_svg([
    ("msg", "r", "PAYLOAD_OPERATION_REQUEST", "ARM &middot; ACTIVATE &middot; DEACTIVATE &middot; DISARM"),
    ("msg", "l", "STATUS", "ACCEPTED &mdash; only when the row declares an activation duration"),
    ("msg", "l", "STATUS", "EXECUTING &mdash; on a later tick"),
    ("msg", "l", "STATUS", "COMPLETED / FAILED / REJECTED, with a result"),
]) + bullets(
    "Match a request by the key <b>requester sys/comp, session_id, request_id, operation</b>. Nothing "
    "else identifies a request, and the Manager never sends a <code>COMMAND_ACK</code> for one.",
    "<code>instance_epoch</code> says which instance the Client meant. <b>0 is stale</b>: the Manager "
    "refuses the request with <code>STALE_INSTANCE</code>, except for a generic stop, which is the "
    "recovery command.",
    "Logic that waits for <code>ACCEPTED</code> hangs forever on a Function whose row declares no "
    "duration: there the ladder starts at <code>EXECUTING</code>.",
)

BODIES["05-results"] = table(
    ["Result", "When it happens", "What a Client does"],
    [["<code>SUCCESS</code>", "the act did what the request asked", "continue"],
     ["<code>FAULT</code>", "a fault ended the Activation", "read the fault record. The Function is not safe"],
     ["<code>STALE_INSTANCE</code>", "the epoch named is not the current one", "re-adopt the epoch from the answer, then retry"],
     ["<code>INVALID_TARGET</code>", "payload or function named as 0, or does not exist", "fix the request. A retry will not help"],
     ["<code>WRONG_STATE</code>", "the Function is not in a state that takes the operation", "wait, or disarm first"],
     ["<code>UNSUPPORTED</code>", "unknown operation, the epoch probe, or a Function that cannot be cancelled", "treat as a refusal, not a retry"],
     ["<code>TEMPORARILY_REJECTED</code>", "no room in record space, or the link budget will not fit", "back off and try later"],
     ["<code>DENIED</code>", "not authorised, or a malformed command parameter", "stop"]],
    cols=["24%", "40%", "36%"]) + bullets(
    "The enum holds 22 values. These eight are the answers this device gives for an operation. The others "
    "belong to machinery these three Functions do not use. <code>CANCELLED</code> and "
    "<code>EXPIRED</code> belong to a cancellation (page 06). <code>PREEMPTED</code>, "
    "<code>DUPLICATE</code>, <code>INHIBITED</code> and <code>UNAVAILABLE</code> belong to arbitration and "
    "to Safe windows.",
    "An unrecognised value is not an error. Treat it as \"the device ended the run somehow\". Read the "
    "stage, and let a human look at the number.",
)

BODIES["06-cancel"] = seq_svg([
    ("msg", "r", "PAYLOAD_OPERATION_CANCEL", "naming the request, with its own request_time"),
    ("msg", "l", "STATUS", "CANCELLING &mdash; while the device puts it out"),
    ("msg", "l", "STATUS", "CANCELLED &mdash; never COMPLETED for that key"),
]) + bullets(
    "A Function with <code>cancel_response_usec</code> zero does not accept cancellation. It answers "
    "<code>UNSUPPORTED</code> with the current stage of the run, and the run continues to its own outcome.",
    "A cancel that arrives too late answers <code>EXPIRED</code> - the window is the cancel's own lifetime, "
    "not the request's.",
    "A cancel naming a request that never existed gets <b>no status at all</b>.",
    "On the shipped rows only one Function declares a cancel window, so <code>UNSUPPORTED</code> is the "
    "common answer here, not the rare one.",
)

BODIES["07-unsolicited"] = seq_svg([
    ("msg", "l", "PAYLOAD_STATE", "scheduled, or pushed when something changes"),
    ("msg", "l", "PAYLOAD_INHIBIT", "a Safe window opens or clears"),
    ("msg", "l", "PAYLOAD_RESOURCE", "the pool moves: remaining, capacity, state"),
    ("msg", "l", "PAYLOAD_MEASUREMENT", "a countdown or a reading"),
]) + bullets(
    "Every report carries <code>change_source</code> - <code>REQUEST</code>, <code>FUNCTION</code> or "
    "<code>POLICY</code> - so a Client can tell its own doing from the device's.",
    "A self-activating Function changes state with <b>no request at all</b> and names itself as the cause: "
    "<code>change_source=FUNCTION</code>, requester <code>0/0</code>.",
    "Deduplicate per-Function copies on <code>report_sequence</code>. A gap means a dropped frame. A "
    "restart of the sequence means a new Instance.",
    "A report can arrive <b>before</b> the <code>COMMAND_ACK</code> of the command that caused it. The "
    "command-level ACK neither acknowledges nor delimits reports, so neither order is a deviation.",
)

BODIES["08-time"] = seq_svg([
    ("msg", "r", "TIMESYNC", "ts1 = host time, tc1 = 0"),
    ("msg", "l", "TIMESYNC", "tc1 = that ts1, target = the requester the Manager answers"),
    ("msg", "r", "OPERATION_REQUEST", "operation NONE, epoch 0 &mdash; the probe"),
    ("msg", "l", "STATUS", "REJECTED / UNSUPPORTED, carrying current_instance_epoch"),
]) + bullets(
    "<b>Two epochs, easily confused.</b> <code>instance_epoch</code> belongs to the payload and to "
    "operations. <code>manager_epoch</code> belongs to the stream rules.",
    "The probe is a <b>refusal by design</b>: never a success, and never stale, so a Client with no epoch "
    "at all can bootstrap from it.",
    "A resend of the probe replays that recorded refusal, epoch included. So a Client that runs for a "
    "long time must use a <b>fresh request id</b> for each probe.",
    "<code>HEARTBEAT</code> runs both ways at 1 Hz, and the device reports link loss through DTR on its own "
    "100 ms poll.",
)

BODIES["09-silence"] = table(
    ["If the request", "Gets", "Because"],
    [["names a different <code>target_system</code> or <code>target_component</code>", "<b>nothing at all</b>", "a router forwards this dialect as a broadcast, so a frame with other targets is not for this Manager"],
     ["has a requester id or <code>session_id</code> of 0", "<b>nothing at all</b>", "the Manager cannot match a status back to it"],
     ["names a payload or Function that does not exist", "<code>REJECTED</code> + <code>INVALID_TARGET</code>", "the request is answerable, so the Manager answers instead of staying silent"],
     ["carries NaN in a spare parameter", "<code>DENIED</code>, no report", "the table fixes those parameters at zero. It allows NaN only for parameter 6 of an interval command"],
     ["asks for <code>COMPONENT_METADATA</code>", "<code>UNSUPPORTED</code>", "this device publishes no catalogue and no metadata, so a Client must not wait for one"]],
    cols=["32%", "24%", "44%"])

BODIES["10-command"] = param_table([
    ["<b>1</b>", "<code>message id</code>", "<code>message id</code>", "which report the command names"],
    ["<b>2</b>", "<code>payload_id</code>", "<code>interval</code>", "an interval is a rate in microseconds"],
    ["<b>3</b>", "<code>function_id</code>", "<code>payload_id</code>", "<code>0</code> selects every entry at that level"],
    ["<b>4</b>", "<code>record selector</code>", "<code>function_id</code>", "resource id, inhibit id or measurement id"],
    ["<b>5</b>", "<code>0</code>", "<code>record selector</code>", "a query's spares must be zero"],
    ["<b>6</b>", "<code>0</code>", "<code>0</code> <em>or</em> <code>NaN</code>", "NaN is legal only here"],
    ["<b>7</b>", "<code>0</code>", "<code>0</code>", "response target, where used"],
]) + bullets(
    "Selectors are exact whole numbers from 0 to 65534, 65535 reserved, and <code>0</code> at a level means "
    "every current entry there. <code>instance_epoch</code> is <b>not</b> a selector: a query always takes "
    "the current instance, and a Client sets aside a reply whose epoch differs.",
    "The <code>COMMAND_ACK</code> repeats the command and the result, but <b>not the selectors</b>. So "
    "keep at most one of each command outstanding to one Manager, or you cannot match an ACK to a request.",
    "<code>PAYLOAD_CATALOGUE_STATUS</code> borrows parameters 4 and 5 for its correlation key, so the "
    "Manager does not police those two as a record selector and a spare.",
)

BODIES["11-op-request"] = (
    anatomy("PAYLOAD_OPERATION_REQUEST", hide=["input"])
    + bullets("<b>The key</b> is <code>requester_system_id</code> + <code>requester_component_id</code> + "
              "<code>session_id</code> + <code>request_id</code>, together with the operation. A resend "
              "under that key replays the recorded answer, so the device does not act twice.",
              "<code>operation</code> is the enum that decides the rest of this page. Its values are on "
              "page 15.",
              "<code>input</code> is a further <code>uint8_t[64]</code>, present for the profile and generic "
              "operations and empty for ARM, ACTIVATE, DEACTIVATE and DISARM.")
    + anatomy("PAYLOAD_OPERATION_CANCEL")
)

BODIES["12-op-status"] = anatomy(
    "PAYLOAD_OPERATION_STATUS",
    show=["request_id", "session_id", "requester_system_id", "requester_component_id",
          "responder_system_id", "responder_component_id",
          "operation", "payload_id", "function_id", "requested_instance_epoch",
          "current_instance_epoch", "stage", "result", "result_time_usec", "time_basis",
          "progress_pct", "cancel_time_usec", "preempting_system_id", "preempting_component_id",
          "preempting_change_source"],
    note_for={"PAYLOAD_OPERATION": "values on p15",
              "PAYLOAD_OPERATION_STAGE": "values on p15",
              "PAYLOAD_OPERATION_RESULT": "page 05",
              "PAYLOAD_CHANGE_SOURCE": "values on p15",
              "PAYLOAD_TIME_BASIS": "page 08"}) + bullets(
    "<b>Correlation</b> is <code>request_id</code>, <code>session_id</code> and the two requester pairs. "
    "These fields let a status find its request. That is why the Manager never sends a "
    "<code>COMMAND_ACK</code> for an operation.",
    "<b>The answer</b> is <code>stage</code> plus <code>result</code>, stamped with "
    "<code>result_time_usec</code>. A replay of a lost status carries that same recorded time, not the "
    "time of the resend.",
    "<b>Two epochs</b>, both here: <code>requested_instance_epoch</code> is what the Client named, "
    "<code>current_instance_epoch</code> is what the device is on. Compare the two to read a "
    "<code>STALE_INSTANCE</code> refusal.",
    "<b>Preemption</b> names the request that displaced this one, when there was one, and who caused it.",
    "The full message also carries <code>output</code> (<code>uint8_t[64]</code>), the profile fields and "
    "a <code>descriptor_revision</code>. This page leaves them out, so it stays on one screen.",
)

BODIES["13-state"] = anatomy("PAYLOAD_STATE", note_for={
    "PAYLOAD_AVAILABILITY": "values on p15", "PAYLOAD_ACTIVATION_STATE": "values on p15",
    "PAYLOAD_HEALTH": "values on p15", "PAYLOAD_DATA_QUALITY": "values on p15",
    "PAYLOAD_CHANGE_SOURCE": "values on p15", "PAYLOAD_SELF_ACTIVATION": "values on p15",
    "PAYLOAD_TIME_BASIS": "page 08"}) + bullets(
    "One field for each question a status panel asks. Is the Function <b>present</b>? Is it "
    "<b>armed</b>? Is it <b>healthy</b>? Is the reading <b>trustworthy</b>? What <b>changed</b> it? Does "
    "it act <b>on its own</b>?",
    "<code>valid_for_msec</code> says how long you may rely on the report, so age it yourself. Stale is "
    "not a state: it is a statement about the report.",
    "<code>report_sequence</code> is the deduplication key per Function and message. A restarted sequence "
    "means a new Instance.",
    "<code>observation_time_usec</code> is on the device's clock. Map it to host time with "
    "<code>TIMESYNC</code> before comparing it to anything local.",
)

BODIES["14-reports"] = (
    '<h2 class="blockttl">Shared spine <span class="id">on PAYLOAD_STATE, RESOURCE, INHIBIT and '
    'MEASUREMENT</span></h2>'
    + table(["Field", "What it is for"],
            [["<code>observation_time_usec</code>", "when the device observed this, on its own clock"],
             ["<code>instance_epoch</code>", "which instance of the payload this belongs to"],
             ["<code>report_sequence</code>", "deduplication, and the tell for a new Instance"],
             ["<code>valid_for_msec</code>", "how long the report may be relied on"],
             ["<code>time_uncertainty_usec</code>", "how sure the device is of its own clock"],
             ["<code>time_basis</code>", "which clock the timestamp is on"],
             ["<code>original_system_id</code> / <code>original_component_id</code>",
              "who really produced it, once a gateway forwards it"]])
    + '<h2 class="blockttl">Then what each one adds</h2>'
    + table(["Message", "Adds", "Enums carried"],
            [["<code>PAYLOAD_INFO</code>", "labels, category, function type, capability flags, "
              "<code>activation_pattern</code>, <code>descriptor_revision</code>",
              "<code>PAYLOAD_ACTIVATION_PATTERN</code>, <code>PAYLOAD_CATEGORY</code>, "
              "<code>PAYLOAD_FUNCTION_TYPE</code>, <code>PAYLOAD_CAPABILITY_FLAGS</code>"],
             ["<code>PAYLOAD_RESOURCE</code>", "<code>resource_id</code>, <code>remaining_count</code>, "
              "<code>capacity</code>, <code>replenishment_epoch</code>", "<code>PAYLOAD_RESOURCE_STATE</code>"],
             ["<code>PAYLOAD_INHIBIT</code>", "<code>inhibit_id</code>, <code>measurement_id</code>, "
              "the measurement's role, and the reason source", "<code>PAYLOAD_INHIBIT_STATE</code>, "
              "<code>PAYLOAD_INHIBIT_REASON</code>, <code>PAYLOAD_INHIBIT_MEASUREMENT_ROLE</code>"],
             ["<code>PAYLOAD_MEASUREMENT</code>", "<code>measurement_id</code>, <code>value</code>, "
              "<code>uncertainty</code> and a valid range", "<code>PAYLOAD_MEASUREMENT_KIND</code>, "
              "<code>PAYLOAD_MEASUREMENT_VALIDITY</code>, <code>PAYLOAD_MEASUREMENT_FLAGS</code>"]],
            cols=["24%", "40%", "36%"])
    + bullets("<code>PAYLOAD_INFO</code> has no <code>report_sequence</code> and no "
              "<code>valid_for_msec</code>: it describes a Function rather than observing it, and comes "
              "round again whenever the descriptor changes.",
              "<code>build_deck.py</code> builds pages 11-15 from the pinned dialect, so a dialect bump moves them "
              "instead of falsifying them.")
)

BODIES["15-enums"] = enum_list("PAYLOAD_OPERATION", "PAYLOAD_OPERATION_STAGE",
                               "PAYLOAD_ACTIVATION_STATE", "PAYLOAD_AVAILABILITY",
                               "PAYLOAD_HEALTH", "PAYLOAD_CHANGE_SOURCE") + bullets(
    "<code>PAYLOAD_OPERATION_RESULT</code> is the largest of these and has its own page - page 05.",
    "Every one of them has an <code>UNKNOWN</code> zero value. Treat <code>UNKNOWN</code> as \"not "
    "reported\", never as a state or an answer.",
    "These values come from the pinned dialect, <code>deps/mavlink-military/military.xml</code>. Generate "
    "your own names from the same pin, instead of copying this page.",
)

BODIES["16-method"] = bullets(
    "<b>The harness is an ordinary Client.</b> A small Python program on the same serial link builds "
    "frames by hand and checks every CRC against the generated headers. It has no privileged access, so a "
    "real Client can see everything the harness sees.",
    "<b>A claim is a wire observation, not a unit test.</b> Each step sends frames, listens for a bounded "
    "window, then asserts what arrived. If a frame never arrives, the claim fails. A green run means the "
    "harness saw the frames, not that some code path executed.",
    "<b>So \"13 / 13\" means this:</b> the harness asserted thirteen things about the wire, and it saw "
    "all thirteen. It is not a coverage figure.",
    "<b>Each run names the image it ran on.</b> Three firmware builds ran: the plain post-pass dropper "
    "row, a fault-capable build and a short-capacity build. The bomb row also gave a capture, because "
    "that is the reference row and it had to come out unchanged.",
    "<b>Read a log like this:</b>",
    title="") + '''<pre class="log">   [ 48.883] PAYLOAD_OPERATION_STATUS   op=ACTIVATE stage=COMPLETED result=SUCCESS fn=2 req=65877445 ...
     PASS  grant-to-completion matches the row's activation_duration_usec (2.0 s)
             -> device clock 2.002 s, host arrival 2.002 s (100 ms device tick)

   [  9.267] STATUSTEXT                 sev=4 'payload stream rule suspended'
     PASS  suspension STATUSTEXT: severity WARNING (4), text 'payload stream rule suspended'</pre>''' + bullets(
    "The bracketed number counts seconds from the start of the capture. The message kind and its decoded "
    "fields follow. A <code>PASS</code> line names the claim and prints the evidence the harness used.",
    "<b>Exit code 0 means the harness saw every labelled claim.</b> Logs, build commands and the failed "
    "attempts sit in <code>.scratch/payload-protocol-conformance/</code>.",
    "<b>What the bench cannot reach.</b> One CDC path with one Client cannot drive the multi-path and "
    "record-space cases, so the 24 host suites carry those instead.",
)

BODIES["17-proven"] = table(
    ["Pattern", "Capture", "Claims"],
    [["One-shot query, stream rules, the probe, epoch refusals, resend replay, <code>TIMESYNC</code> naming its requester",
      "<code>dropper-runA</code>, <code>bomb-surface-runB2</code>", "34 / 34 &nbsp;&middot;&nbsp; 19 / 19"],
     ["<code>ACCEPTED</code> then <code>EXECUTING</code> then <code>COMPLETED</code>, grant-to-completion "
      "matching the row, CONTINUOUS holding ACTIVE on renewal alone, and INDEFINITE repeating",
      "<code>dropper-runA</code>", "34 / 34"],
     ["<code>CANCELLING</code> then <code>CANCELLED</code>, never <code>COMPLETED</code>",
      "<code>bomb-cancel-runB</code>", "8 / 8"],
     ["Suspension and resumption, the Function dark between the two status texts",
      "<code>suspend-runC</code>, <code>suspend-runD</code>", "13 / 13 both"],
     ["A fault ending a run: <code>FAILED</code>, <code>health=FAULT</code>, and the Fail-safe Instance restart",
      "<code>fault-runK</code>", "9 / 9"],
     ["The silences, and <code>INVALID_TARGET</code>", "every capture above", "three images"]],
    cols=["52%", "28%", "20%"]) + bullets(
    "Nothing in this deck rests on a host suite alone. The captures watched every stage, every result "
    "named here, and both status texts arrive on the wire.",
    "The captures also caught the harness and one real Client making mistakes. The device was right to "
    "refuse both: <code>NaN</code> in a spare parameter, and a reused request id carrying a stale "
    "recorded epoch. The write-up records both with the runs, because they are the reason three green "
    "suites were not enough.",
    "Full write-up: <code>.scratch/payload-protocol-conformance/bench-capture-conformance.md</code>, "
    "including what each failed attempt was actually caused by.",
)


CSS = """/* Communication patterns - one idea per page. */
:root{
  --ink:#151a21; --soft:#5b6675; --rule:#dfe4ea; --bg:#fbfcfd;
  --client:#1f6feb; --manager:#0d7a45;
  --query:#1f6feb; --stream:#0d7a45; --capacity:#6b4bb3;
  --operation:#b4530a; --cancel:#a4243b; --clock:#4a5462; --cover:#334155;
  --mono:ui-monospace,SFMono-Regular,"SF Mono",Menlo,Consolas,monospace;
}
*{box-sizing:border-box}
html,body{margin:0;background:var(--bg);color:var(--ink)}
body{font:17px/1.65 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,Helvetica,Arial,sans-serif}
.page{max-width:940px;margin:0 auto;padding:60px 32px 36px;min-height:calc(100vh - 68px);
  display:flex;flex-direction:column;justify-content:center}
.kicker{margin:0 0 10px;font-size:12px;letter-spacing:.14em;text-transform:uppercase;color:var(--soft);
  display:flex;align-items:center;gap:10px}
.kicker .num{font-family:var(--mono);font-size:12.5px;background:var(--tone,#334155);color:#fff;
  padding:3px 7px;border-radius:4px;letter-spacing:.04em}
h1{margin:0 0 8px;font-size:34px;line-height:1.15;letter-spacing:-.018em;font-weight:650}
.lead{margin:0 0 30px;font-size:19px;color:var(--soft);max-width:62ch}
h2.blockttl{margin:30px 0 10px;font-size:12px;letter-spacing:.12em;text-transform:uppercase;
  color:var(--soft);font-weight:600}
h2.blockttl:first-child{margin-top:4px}
.id{text-transform:none;letter-spacing:0;font-family:var(--mono);font-size:12px;color:#8a94a2}
.plain{margin:6px 0 0;max-width:66ch;color:var(--soft)}
.seq{display:block;width:100%;height:auto;margin:6px 0 4px}
.lifeline{stroke:#c8d1dc;stroke-width:1;stroke-dasharray:3 5}
.lane{font-family:-apple-system,system-ui,sans-serif;font-size:13px;letter-spacing:.12em;
  text-transform:uppercase;font-weight:600}
.lane.c{fill:var(--client)} .lane.m{fill:var(--manager)}
.wire{stroke:var(--tone,var(--clock));stroke-width:2}
marker path{fill:var(--tone,var(--clock))}
.msglbl{font-family:var(--mono);font-size:15px;fill:var(--ink)}
.sub{font-family:-apple-system,system-ui,sans-serif;font-size:13.5px;fill:var(--soft)}
.note{font-size:13px;fill:var(--soft)}
ul.notes{margin:24px 0 0;padding:0 0 0 20px;max-width:76ch}
ul.notes li{margin:0 0 13px}
ul.notes li::marker{color:var(--tone,var(--clock))}
code{font-family:var(--mono);font-size:.88em;background:#eef1f6;padding:1px 5px;border-radius:3px}
b{font-weight:650}
table.data{width:100%;border-collapse:collapse;margin-top:4px;font-size:16px}
table.data th{text-align:left;font-size:12px;letter-spacing:.1em;text-transform:uppercase;
  color:var(--soft);font-weight:600;padding:0 14px 11px 0;border-bottom:1.5px solid var(--tone,var(--clock))}
table.data td{padding:14px 14px 14px 0;border-bottom:1px solid var(--rule);vertical-align:top}
table.data tr:last-child td{border-bottom:none}
.ahead,.arow{display:grid;grid-template-columns:minmax(0,1.55fr) auto minmax(0,1fr);
  align-items:baseline;gap:4px 10px}
.ahead{margin:14px 0 2px;font-size:12px;letter-spacing:.1em;text-transform:uppercase;
  color:var(--soft);font-weight:600}
.ahead span+span{text-align:left}
.anatgrid{display:grid;grid-template-columns:1fr 1fr;gap:0 44px}
.arow{padding:6px 0;border-bottom:1px solid var(--rule);min-width:0}
.arow code{font-size:13px;line-height:1.45;overflow-wrap:anywhere}
.arow i{font-style:normal;font-family:var(--mono);font-size:12px;color:#98a2b0}
.arow .chip{max-width:100%;overflow-wrap:anywhere}
.chip{font-family:var(--mono);font-size:12px;background:#fff;border:1px solid var(--rule);
  border-radius:5px;padding:3px 7px;color:var(--ink);display:inline-block}
.chip em{font-style:normal;color:#9aa4b1;margin-left:6px}
.chip.none{border:none;background:none;padding:0}
.chip.none::after{content:"\\2014";color:#a9b2bf}
.xref{font-size:12px;color:var(--soft);margin-left:6px}
table.params td:first-child{font-family:var(--mono);color:var(--soft)}
.enums{margin-top:4px}
.enumrow{margin:0 0 20px}
.enumrow h3{margin:0 0 7px;font-size:15px;font-weight:650}
.enumrow h3 .cnt{font-family:var(--mono);font-size:12px;color:#8a94a2;margin-left:8px;font-weight:400}
.chips{display:flex;flex-wrap:wrap;gap:6px}
.chip{font-family:var(--mono);font-size:12.5px;background:#fff;border:1px solid var(--rule);
  border-radius:5px;padding:4px 8px;color:var(--ink)}
.chip i{font-style:normal;font-size:12px;color:#9aa4b1;margin-left:5px}
pre.log{font-family:var(--mono);font-size:12.5px;line-height:1.75;background:#fff;border:1px solid var(--rule);
  border-left:3px solid var(--tone,var(--clock));border-radius:8px;padding:14px 16px;overflow-x:auto;margin:6px 0 0}
.map{display:grid;grid-template-columns:1fr 1fr;gap:40px;margin-top:6px}
ol.shapes{list-style:none;margin:0;padding:0}
ol.shapes li{margin:0 0 11px}
ol.shapes a{display:flex;flex-direction:column;gap:3px;text-decoration:none;color:inherit;
  background:#fff;border:1px solid var(--rule);border-left:3px solid var(--tone,var(--clock));
  border-radius:8px;padding:13px 16px}
ol.shapes b{font-size:17.5px}
ol.shapes span{font-size:14px;color:var(--soft)}
.warn{color:var(--cancel)}
footer.nav{max-width:940px;margin:0 auto;padding:0 32px 40px;display:flex;align-items:center;
  justify-content:space-between;font-size:14.5px}
footer.nav a{color:var(--tone,var(--clock));text-decoration:none;font-weight:600}
footer.nav a:hover{text-decoration:underline}
footer.nav .count{color:var(--soft);font-family:var(--mono);font-size:13px}
footer.nav .hide{visibility:hidden}
#diag{display:none}
@media (max-width:820px){.map{grid-template-columns:1fr}h1{font-size:29px}.page{padding-top:40px}}
@media print{.page{min-height:0;padding:0}footer.nav{display:none}body{background:#fff}}
"""

DIAG = """(function () {
  // This deck is reviewed by measurement, not by eye: no model in the loop here takes image input.
  function rects(sel) {
    return Array.prototype.map.call(document.querySelectorAll(sel), function (el) {
      var r = el.getBoundingClientRect();
      return { r: r, t: (el.textContent || '').trim().slice(0, 30) };
    });
  }
  function hits(a, b) {
    return !(a.right <= b.left || a.left >= b.right || a.bottom <= b.top || a.top >= b.bottom);
  }
  var labels = rects('svg text'), wires = rects('svg line.wire'), cells = rects('td'), bad = [], i, j;
  function pair(list) {
    for (i = 0; i < list.length; i++)
      for (j = i + 1; j < list.length; j++)
        if (hits(list[i].r, list[j].r)) bad.push(list[i].t + ' / ' + list[j].t);
  }
  pair(labels); pair(cells);
  for (i = 0; i < labels.length; i++)
    for (j = 0; j < wires.length; j++) {
      var w = wires[j].r;
      if (hits(labels[i].r, {left: w.left, right: w.right, top: w.top - 3, bottom: w.bottom + 3}))
        bad.push('on-wire:' + labels[i].t);
    }
  var tiny = 0;
  Array.prototype.forEach.call(document.querySelectorAll('body *'), function (el) {
    if (!el.children.length && el.textContent && el.textContent.trim() &&
        parseFloat(getComputedStyle(el).fontSize) < 12) tiny++;
  });
  var over = document.documentElement.scrollWidth - document.documentElement.clientWidth;
  var h = Math.round(document.querySelector('.page').getBoundingClientRect().height);
  document.title = 'DIAG ' + location.pathname.split('/').pop() +
    ' | collisions=' + bad.length + (bad.length ? ' [' + bad.slice(0, 3).join(' ;; ') + ']' : '') +
    ' | overflow=' + over + ' | tiny=' + tiny + ' | h=' + h;
})();
"""


def page(idx):
    slug, kicker, title, lead, tone = PAGES[idx]
    prev = SLUGS[idx - 1] if idx > 0 else None
    nxt = SLUGS[idx + 1] if idx < len(SLUGS) - 1 else None
    back = (f'<a href="index.html">&#8592; Contents</a>' if prev is None
            else f'<a href="{prev}.html">&#8592; {TITLES[prev]}</a>')
    fwd = f'<a href="{nxt}.html">{TITLES[nxt]} &#8594;</a>' if nxt else '<span class="hide">.</span>'
    return f'''<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title} - Payload Manager and Client</title>
<link rel="stylesheet" href="patterns.css">
</head><body class="tone-{TONE[tone]}">
<main class="page">
  <p class="kicker"><span class="num">{idx:02d}</span>{kicker}</p>
  <h1>{title}</h1>
  <p class="lead">{lead}</p>
  {BODIES[slug]}
</main>
<footer class="nav">{back}<span class="count">{idx} / {len(SLUGS) - 1}</span>{fwd}</footer>
<script src="diag.js"></script>
</body></html>
'''


if __name__ == "__main__":
    open(os.path.join(HERE, "patterns.css"), "w").write(CSS)
    open(os.path.join(HERE, "diag.js"), "w").write(DIAG)
    for i in range(len(PAGES)):
        open(os.path.join(HERE, PAGES[i][0] + ".html"), "w").write(page(i))
    print(f"wrote {len(PAGES)} pages; dialect read from "
          f"{'military.xml' if MSGS else 'MISSING - tables will warn'}")
