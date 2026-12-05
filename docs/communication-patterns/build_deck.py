#!/usr/bin/env python3
"""Emit the paginated communication-patterns deck."""
import os

OUT = "/Users/user/Documents/evan_projects/teensy_mavlink/docs/communication-patterns"
W, XC, XM = 1000, 210, 790
Y0, DY = 64, 96

PAGES = [
    ("index", "cover", "Payload Manager &#8646; Client",
     "How the two components talk on one serial link",
     "cover"),
    ("01-query", "query", "One-shot query",
     "Ask once, get the report once, get an acknowledgement either way",
     "query"),
    ("02-stream", "stream", "Stream rule",
     "Ask once, get it forever, until you take it away",
     "stream"),
    ("03-capacity", "capacity", "Link capacity",
     "When the schedule will not fit, a rule is suspended - and someone says so",
     "capacity"),
    ("04-operation", "operation", "Operation",
     "Do something to a Function, then follow it to an end",
     "operation"),
    ("05-results", "operation", "The results a Client must handle",
     "Every ending an operation can reach, and what each one obliges you to do",
     "table"),
    ("06-cancel", "cancel", "Cancellation",
     "Take back a request that is still running - if that Function allows it",
     "cancel"),
    ("07-unsolicited", "stream", "Reports the Client never asked for",
     "The device re-notes what changed, and says who changed it",
     "push"),
    ("08-time", "clock", "Time, and which epoch means what",
     "Two epoch counters that are easy to confuse, and one probe that tells them apart",
     "clock"),
    ("09-silence", "clock", "The deliberate silences",
     "Requests that are answered with nothing - and the ones that must not be",
     "table"),
    ("10-evidence", "clock", "What the bench proved",
     "Every pattern above, and the capture that witnesses it",
     "table"),
]

NAV_ORDER = [p[0] for p in PAGES]


def seq_svg(items):
    """items: list of ('msg', dir, label, sub) or ('note', side, [lines])."""
    rows = []
    y = Y0
    for kind, a, b, c in items:
        if kind == "note":
            side_x = XC if a == "c" else XM
            anchor = "start" if a == "c" else "end"
            tx = side_x - 16 if a == "m" else side_x + 16
            for i, line in enumerate(b):
                rows.append(
                    f'<text class="note" x="{tx}" y="{y + i * 17}" text-anchor="{anchor}">{line}</text>')
            y += DY
            continue
        x1, x2 = (XC, XM) if a == "r" else (XM, XC)
        head = "url(#arr)"  # orient="auto" turns the same head round
        mid = (XC + XM) / 2
        sub = f'<text class="sub" x="{mid}" y="{y + 20}" text-anchor="middle">{c}</text>' if c else ""
        rows.append(
            f'<line class="wire" x1="{x1}" y1="{y}" x2="{x2}" y2="{y}" marker-end="{head}"/>'
            f'<text class="msglbl" x="{mid}" y="{y - 12}" text-anchor="middle">{b}</text>{sub}')
        y += DY
    h = y + 12
    return f'''<svg class="seq" viewBox="0 0 {W} {h}" role="img">
  <defs>
    <marker id="arr" markerWidth="9" markerHeight="9" refX="8.5" refY="4.5" orient="auto"><path d="M0,0 L9,4.5 L0,9 z"/></marker>
  </defs>
  <line class="lifeline" x1="{XC}" y1="34" x2="{XC}" y2="{h - 8}"/>
  <line class="lifeline" x1="{XM}" y1="34" x2="{XM}" y2="{h - 8}"/>
  <text class="lane c" x="{XC}" y="20" text-anchor="middle">Client</text>
  <text class="lane m" x="{XM}" y="20" text-anchor="middle">Payload Manager</text>
  {"".join(rows)}
</svg>'''


def page(slug, kicker, title, lead, body_html, tone, idx):
    prev = NAV_ORDER[idx - 1] if idx > 0 else None
    nxt = NAV_ORDER[idx + 1] if idx < len(NAV_ORDER) - 1 else None
    links = []
    links.append(f'<a href="{"index.html" if prev is None else prev + ".html"}">&#8592; {"Contents" if prev is None else prev_title(prev)}</a>')
    links.append(f'<a href="{nxt + ".html"}" class="{"hide" if nxt is None else ""}">{next_title(nxt)} &#8594;</a>' if nxt else '<span class="hide">.</span>')
    return f'''<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title} - Payload Manager and Client</title>
<link rel="stylesheet" href="patterns.css">
</head><body class="tone-{tone}">
<main class="page">
  <p class="kicker"><span class="num">{idx:02d}</span>{kicker}</p>
  <h1>{title}</h1>
  <p class="lead">{lead}</p>
  {body_html}
</main>
<footer class="nav">
  {links[0]}
  <span class="count">{idx} / {len(NAV_ORDER) - 1}</span>
  {links[1]}
</footer>
<script src="diag.js"></script>
</body></html>
'''


def prev_title(slug):
    return dict((p[0], p[2]) for p in PAGES)[slug]


next_title = prev_title


# ------------------------------------------------------------------ content
def bullets(*items, title=None):
    h = f'<h2 class="blockttl">{title}</h2>' if title else ""
    return h + '<ul class="notes">' + "".join(f"<li>{i}</li>" for i in items) + "</ul>"


def table(head, rows, cols=None):
    cg = f'<colgroup>{"".join(f"<col style=\'width:{w}\'>" for w in cols)}</colgroup>' if cols else ""
    return ('<table class="data">' + cg + "<thead><tr>" +
            "".join(f"<th>{h}</th>" for h in head) + "</tr></thead><tbody>" +
            "".join("<tr>" + "".join(f"<td>{c}</td>" for c in r) + "</tr>" for r in rows) +
            "</tbody></table>")


BODIES = {}

BODIES["index"] = f'''
<div class="map">
  <div class="mapcol"><h2 class="blockttl">The Client asks</h2>
    <ol class="shapes">
      <li><a href="01-query.html"><b>One-shot query</b><span>one report, then an ACK</span></a></li>
      <li><a href="02-stream.html"><b>Stream rule</b><span>set an interval, or take it away</span></a></li>
      <li><a href="04-operation.html"><b>Operation</b><span>ARM, ACTIVATE, DEACTIVATE, DISARM</span></a></li>
      <li><a href="06-cancel.html"><b>Cancellation</b><span>take back a running request</span></a></li>
    </ol>
  </div>
  <div class="mapcol"><h2 class="blockttl">The Manager sends</h2>
    <ol class="shapes">
      <li><a href="07-unsolicited.html"><b>Reports</b><span>scheduled, or pushed when something changes</span></a></li>
      <li><a href="03-capacity.html"><b>Status texts</b><span>a rule suspended, a rule resumed</span></a></li>
      <li><a href="08-time.html"><b>Time and liveness</b><span>TIMESYNC, HEARTBEAT, epochs</span></a></li>
    </ol>
  </div>
</div>
{bullets("Device is <code>sys 2 comp 190</code>; the Client is <code>sys 1</code>.",
         "The device polls its link and runs its ladder on a <b>100 ms tick</b>, so about <b>10 Hz per Function</b> is the ceiling on whatever rate a Client installs.",
         "Read the ten pages in order, or jump to the one you need - each carries one idea.",
         title="Two facts worth knowing first")}
'''

BODIES["01-query"] = seq_svg([
    ("msg", "r", "MAV_CMD_REQUEST_MESSAGE", "command 512"),
    ("msg", "l", "PAYLOAD_STATE", "one frame per matching record"),
    ("msg", "l", "COMMAND_ACK", "ACCEPTED, or the refusal"),
]) + bullets(
    "Selectors sit in fixed parameters: <b>1</b> message id, <b>2</b> payload, <b>3</b> function, <b>4</b> record. Parameters <b>5</b> and <b>6</b> must be <b>zero</b>, and <b>7</b> is the response target, also zero.",
    "A spare left at <code>NaN</code> is a malformed parameter, not a zero: the answer is <code>DENIED</code> and no report at all.",
    "A selector that names nothing is <code>FAILED</code>. <code>PAYLOAD_CATALOGUE_STATUS</code> is the one exception - it carries its correlation key in parameters 4 and 5.",
    "One-shot replies are drawn only from the spare capacity the schedule leaves over, never from the reserve.",
)

BODIES["02-stream"] = seq_svg([
    ("msg", "r", "MAV_CMD_SET_MESSAGE_INTERVAL", "command 511 &middot; interval in parameter 2"),
    ("msg", "l", "COMMAND_ACK", "ACCEPTED &middot; TEMPORARILY_REJECTED &middot; DENIED"),
    ("msg", "l", "PAYLOAD_STATE", "then scheduled, on the Manager's own clock"),
    ("msg", "l", "PAYLOAD_STATE", "&hellip;"),
]) + bullets(
    "<code>-1</code> removes the rule; <code>0</code> restores the configured default interval for that message.",
    "Rules belong to the <b>output path</b>, not to the Client that installed them - everyone on that path receives them, so a stream is neither a private subscription nor access control.",
    "Overlapping rules on one Function collapse to a single schedule. They do not each keep their own copy.",
    "An install that will not fit inside the link budget is refused outright and changes nothing. The existing schedule is never quietly trimmed to make room.",
)

BODIES["03-capacity"] = seq_svg([
    ("msg", "r", "MAV_CMD_SET_MESSAGE_INTERVAL", "the install that tips the budget over"),
    ("msg", "l", "COMMAND_ACK", "ACCEPTED"),
    ("msg", "l", "STATUSTEXT", 'WARNING &middot; "payload stream rule suspended"'),
    ("msg", "r", "MAV_CMD_SET_MESSAGE_INTERVAL", "-1: make room"),
    ("msg", "l", "STATUSTEXT", 'INFO &middot; "payload stream rule resumed"'),
]) + bullets(
    "These two notices are the <b>only</b> status texts the Manager emits, and they are rate-limited to one a second so a rule flapping across the bound cannot flood the link.",
    "A status text carries <b>no correlation key</b>: capacity belongs to the output path, and the notice can arrive in the same batch as the <code>COMMAND_ACK</code> of the command that tipped it over.",
    "On the bench the suspended Function went dark for <b>3.508 s</b> while the other two kept their schedule, then came back at its configured default.",
)

BODIES["04-operation"] = seq_svg([
    ("msg", "r", "PAYLOAD_OPERATION_REQUEST", "ARM &middot; ACTIVATE &middot; DEACTIVATE &middot; DISARM"),
    ("msg", "l", "STATUS", "ACCEPTED &mdash; only when the row declares an activation duration"),
    ("msg", "l", "STATUS", "EXECUTING &mdash; on a later tick"),
    ("msg", "l", "STATUS", "COMPLETED / FAILED / REJECTED, with a result"),
]) + bullets(
    "Correlated by the key <b>requester sys/comp, session_id, request_id, operation</b>. Nothing else identifies a request.",
    "Operation status messages are <b>never queried and never streamed</b>: they belong to the request that caused them.",
    "<code>instance_epoch</code> says which instance the Client meant; <b>0 is stale</b> and is refused <code>STALE_INSTANCE</code>, except for a generic stop. And logic that waits for <code>ACCEPTED</code> hangs on a Function whose row declares no duration - there the ladder starts at <code>EXECUTING</code>.",
)

BODIES["05-results"] = table(
    ["Result", "When it happens", "What a Client does"],
    [["<code>SUCCESS</code>", "the act did what was asked", "carry on"],
     ["<code>FAULT</code>", "a fault ended the Activation", "read the fault record; the Function is not safe"],
     ["<code>STALE_INSTANCE</code>", "the epoch named is not the current one", "re-adopt the epoch from the answer, then retry"],
     ["<code>INVALID_TARGET</code>", "payload or function named as 0, or does not exist", "fix the selector; this is a bug in the request"],
     ["<code>WRONG_STATE</code>", "the Function is not in a state that takes the operation", "wait or disarm; do not retry blindly"],
     ["<code>UNSUPPORTED</code>", "unknown operation, the epoch probe, or a Function that cannot be cancelled", "handle as refusal, not as an error to retry"],
     ["<code>TEMPORARILY_REJECTED</code>", "no room in record space, or the link budget will not fit", "back off and retry later"],
     ["<code>DENIED</code>", "not authorised, or a malformed parameter", "stop; retrying will not help"]],
    cols=["22%", "40%", "38%"])

BODIES["06-cancel"] = seq_svg([
    ("msg", "r", "PAYLOAD_OPERATION_CANCEL", "naming the request, with its own request_time"),
    ("msg", "l", "STATUS", "CANCELLING &mdash; while the device puts it out"),
    ("msg", "l", "STATUS", "CANCELLED &mdash; never COMPLETED for that key"),
]) + bullets(
    "A Function whose <code>cancel_response_usec</code> is zero declares itself <b>not cancellable</b>. It answers <code>UNSUPPORTED</code> at the run's current stage, and the run then carries on to its own outcome.",
    "A cancel that arrives too late answers <code>EXPIRED</code> - the window is the cancel's own lifetime, not the request's.",
    "A cancel naming a request that never existed gets <b>no status at all</b>.",
    "On the shipped rows only one Function declares a cancel window, so <code>UNSUPPORTED</code> is the common answer, not the rare one.",
)

BODIES["07-unsolicited"] = seq_svg([
    ("msg", "l", "PAYLOAD_STATE", "scheduled, or pushed when something changes"),
    ("msg", "l", "PAYLOAD_INHIBIT", "a Safe window opens or clears"),
    ("msg", "l", "PAYLOAD_RESOURCE", "the pool moves: remaining, capacity, state"),
    ("msg", "l", "PAYLOAD_MEASUREMENT", "a countdown or a reading"),
]) + bullets(
    "Every report carries <code>change_source</code> - <code>REQUEST</code>, <code>FUNCTION</code> or <code>POLICY</code> - so a Client can tell its own doing from the device's.",
    "A self-activating Function changes state with <b>no request at all</b> and names itself as the cause: <code>change_source=FUNCTION</code>, requester <code>0/0</code>.",
    "Deduplicate per-Function copies on <code>report_sequence</code>. A gap is a dropped frame; a restart of the sequence is a new Instance.",
    "A report can arrive <b>before</b> the <code>COMMAND_ACK</code> of the command that caused it. That is not a deviation: the command-level ACK neither acknowledges nor delimits reports.",
)

BODIES["08-time"] = seq_svg([
    ("msg", "r", "TIMESYNC", "ts1 = host time, tc1 = 0"),
    ("msg", "l", "TIMESYNC", "tc1 = that ts1, target = the requester being answered"),
    ("msg", "r", "OPERATION_REQUEST", "operation NONE, epoch 0 &mdash; the probe"),
    ("msg", "l", "STATUS", "REJECTED / UNSUPPORTED, carrying current_instance_epoch"),
]) + bullets(
    "<b>Two epochs, easily confused.</b> <code>instance_epoch</code> belongs to the payload and to operations. <code>manager_epoch</code> belongs to the stream rules.",
    "The probe is a <b>refusal by design</b>. It is never a success, and it is never stale - a Client with no epoch at all can bootstrap from it.",
    "A resend of the probe replays that recorded refusal, with the epoch recorded at the time - so a long-lived Client must probe with a <b>fresh request id</b>, not reuse one.",
    "<code>HEARTBEAT</code> runs both ways at 1 Hz; the device reports link loss through DTR on its own 100 ms poll.",
)

BODIES["09-silence"] = table(
    ["A request that&hellip;", "Gets", "Because"],
    [["names a different <code>target_system</code> or <code>target_component</code>", "<b>nothing at all</b>", "a router forwards this dialect as a broadcast; it was not for this Manager"],
     ["has a requester id or <code>session_id</code> of 0", "<b>nothing at all</b>", "no status could be matched back to it"],
     ["names a payload or Function that does not exist", "<code>REJECTED</code> + <code>INVALID_TARGET</code>", "answerable, so the Client must be told rather than left waiting"],
     ["carries NaN in a spare parameter", "<code>DENIED</code>, no report", "the table fixes those parameters at zero; NaN is allowed only for parameter 6 of an interval command"],
     ["asks for <code>COMPONENT_METADATA</code>", "<code>UNSUPPORTED</code>", "no catalogue or metadata is published here, so a Client must not wait for one"]],
    cols=["34%", "24%", "42%"])

BODIES["10-evidence"] = table(
    ["Pattern", "Capture", "Claims"],
    [["Query, stream rules, probe, epochs, resend replay, TIMESYNC naming its requester", "<code>dropper-runA</code>, <code>bomb-surface-runB2</code>", "34 / 34 &nbsp; 19 / 19"],
     ["<code>ACCEPTED</code> then <code>EXECUTING</code> then <code>COMPLETED</code>; grant-to-completion matching the row; CONTINUOUS holding ACTIVE on renewal alone; INDEFINITE repeating", "<code>dropper-runA</code>", "34 / 34"],
     ["<code>CANCELLING</code> then <code>CANCELLED</code>, never <code>COMPLETED</code>", "<code>bomb-cancel-runB</code>", "8 / 8"],
     ["Suspension and resumption, the Function dark between the two status texts", "<code>suspend-runC</code>, <code>suspend-runD</code>", "13 / 13 both"],
     ["A fault ending a run: <code>FAILED</code>, <code>health=FAULT</code>, and the Fail-safe Instance restart", "<code>fault-runK</code>", "9 / 9"],
     ["The silences, and <code>INVALID_TARGET</code>", "every capture above", "witnessed on three images"]],
    cols=["50%", "30%", "20%"]) + bullets(
        "Logs and build commands live in <code>.scratch/payload-protocol-conformance/</code>, with the failed attempts and what each one actually caused.",
        "The board needs a press of the program button to enter the bootloader and a second press to start the app afterwards - the command-line loader cannot soft-reboot on macOS.",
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
.kicker .num{font-family:var(--mono);font-size:12px;background:var(--tone,#334155);color:#fff;
  padding:3px 7px;border-radius:4px;letter-spacing:.04em}
h1{margin:0 0 8px;font-size:34px;line-height:1.15;letter-spacing:-.018em;font-weight:650}
.lead{margin:0 0 30px;font-size:19px;color:var(--soft);max-width:60ch}
h2.blockttl{margin:34px 0 10px;font-size:12px;letter-spacing:.12em;text-transform:uppercase;color:var(--soft);font-weight:600}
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
ul.notes{margin:26px 0 0;padding:0 0 0 20px;max-width:74ch}
ul.notes li{margin:0 0 14px}
ul.notes li::marker{color:var(--tone,var(--clock))}
code{font-family:var(--mono);font-size:.9em;background:#eef1f6;padding:1px 5px;border-radius:3px}
b{font-weight:650}
table.data{width:100%;border-collapse:collapse;margin-top:6px;font-size:16px}
table.data th{text-align:left;font-size:11.5px;letter-spacing:.1em;text-transform:uppercase;
  color:var(--soft);font-weight:600;font-size:12px;padding:0 14px 11px 0;border-bottom:1.5px solid var(--tone,var(--clock))}
table.data td{padding:16px 14px 16px 0;border-bottom:1px solid var(--rule);vertical-align:top}
table.data tr:last-child td{border-bottom:none}
.map{display:grid;grid-template-columns:1fr 1fr;gap:44px;margin-top:10px}
ol.shapes{list-style:none;margin:0;padding:0;counter-reset:s}
ol.shapes li{margin:0 0 12px}
ol.shapes a{display:flex;flex-direction:column;gap:3px;text-decoration:none;color:inherit;
  background:#fff;border:1px solid var(--rule);border-left:3px solid var(--tone,var(--clock));
  border-radius:8px;padding:13px 16px}
ol.shapes a:hover{border-color:var(--tone,var(--clock));background:#fff}
ol.shapes b{font-size:17.5px}
ol.shapes span{font-size:14px;color:var(--soft)}
footer.nav{max-width:940px;margin:0 auto;padding:0 32px 40px;display:flex;align-items:center;
  justify-content:space-between;font-size:14.5px}
footer.nav a{color:var(--tone,var(--clock));text-decoration:none;font-weight:600}
footer.nav a:hover{text-decoration:underline}
footer.nav .count{color:var(--soft);font-family:var(--mono);font-size:12.5px}
footer.nav .hide{visibility:hidden}
#diag{display:none}
@media (max-width:820px){.map{grid-template-columns:1fr}h1{font-size:31px}.page{padding-top:44px}}
@media print{.page{min-height:0;padding:0}footer.nav{display:none}body{background:#fff}}
"""

DIAG = """(function () {
  // Layout self-check: this deck is reviewed by measurement, not by eye.
  function rects(sel) {
    return Array.prototype.map.call(document.querySelectorAll(sel), function (el) {
      var r = el.getBoundingClientRect();
      return { el: el, r: r, t: (el.textContent || '').trim().slice(0, 34) };
    });
  }
  function hits(a, b) {
    return !(a.right <= b.left || a.left >= b.right || a.bottom <= b.top || a.top >= b.bottom);
  }
  var labels = rects('svg text'), wires = rects('svg line.wire'), bad = [], i, j;
  for (i = 0; i < labels.length; i++) {
    for (j = i + 1; j < labels.length; j++) {
      if (hits(labels[i].r, labels[j].r)) bad.push('text+text:' + labels[i].t + ' / ' + labels[j].t);
    }
    for (j = 0; j < wires.length; j++) {
      var w = wires[j].r;
      if (hits(labels[i].r, {left: w.left, right: w.right, top: w.top - 3, bottom: w.bottom + 3})) {
        bad.push('text+wire:' + labels[i].t);
      }
    }
  }
  var tiny = [];
  Array.prototype.forEach.call(document.querySelectorAll('body *'), function (el) {
    if (!el.textContent || !el.textContent.trim()) return;
    if (el.children.length) return;
    var fs = parseFloat(getComputedStyle(el).fontSize);
    if (fs < 12) tiny.push(el.tagName + ':' + fs);
  });
  var over = document.documentElement.scrollWidth - document.documentElement.clientWidth;
  document.title = 'DIAG ' + location.pathname.split('/').pop() +
    ' | collisions=' + bad.length + (bad.length ? ' [' + bad.slice(0, 4).join(' ;; ') + ']' : '') +
    ' | overflow=' + over + ' | tiny=' + tiny.length +
    ' | h=' + Math.round(document.querySelector('.page').getBoundingClientRect().height);
})();
"""

TONE = {"cover": "cover", "query": "query", "stream": "stream", "capacity": "capacity",
        "operation": "operation", "cancel": "cancel", "clock": "clock", "push": "stream",
        "table": "clock"}

os.makedirs(OUT, exist_ok=True)
open(os.path.join(OUT, "patterns.css"), "w").write(CSS)
open(os.path.join(OUT, "diag.js"), "w").write(DIAG)
for i, (slug, kicker, title, lead, tone) in enumerate(PAGES):
    body = BODIES[slug]
    open(os.path.join(OUT, slug + ".html"), "w").write(
        page(slug, kicker.upper(), title, lead, body, TONE[tone], i))
print("wrote", len(PAGES), "pages to", OUT)
