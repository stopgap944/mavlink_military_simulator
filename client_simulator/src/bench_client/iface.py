"""The terminal interface: fixed regions, dirty flags, changed cells.

Plain terminal escape codes, no curses. Cursor positioning is owned here:
the renderer lays the regions out into a screen model, diffs that model
against the one last shown, and asks the terminal only for the cells that
changed. The terminal is a three-method object - clear, move, write - so a
test can watch every rewrite request without parsing escape codes, and the
real ANSI adapter sits outside the session seam.

Rendering is coalesced to about ten hertz regardless of stream rate: a tick
only draws when the injected clock has moved a coalesce window since the
last draw, or when the caller forces it (a key press, so a mis-press shows
at once). Freezing pauses the draw only - notes keep arriving, the model
and the recording keep running - and unpausing forces a draw of the
present. A resize re-layouts and redraws the whole screen once.
"""
from collections import namedtuple

from bench_client.operations import refusal_owner
from bench_client.screen import changed_cells, layout_regions, region
from bench_client.staleness import CURRENT, NEVER, classify

ViewState = namedtuple("ViewState", ("catalogue", "controls", "exchanges",
                                     "device", "rules", "cadence"),
                       defaults=(None, None))

# The device tick is 100 ms, so no panel value can move faster than this.
COALESCE_USEC = 100_000

# A device silent for three of its one-hertz beats reads as link-down,
# not as a slow device.
LINK_DOWN_USEC = 3_000_000

# Report kinds whose delivered rate the stream-rates region tracks: one row
# each, whether or not a Stream rule is on it now, so the region keeps its
# height and the regions below it never move when a rule goes on or off.
RATE_KINDS = ("PAYLOAD_STATE", "PAYLOAD_RESOURCE", "PAYLOAD_INHIBIT",
              "PAYLOAD_MEASUREMENT")

# The device's own bound on what any installed rate can deliver, stated once
# a rule is on and so has something to mislead about.
TICK_NOTE = "the device tick caps one Function at about 10 Hz"

# The report messages the session notes for the panels: everything
# streamable, whatever the rate region ends up showing. PAYLOAD_INFO is a
# report like any other but has no rate row of its own: it carries no
# validity period and describes the catalogue rather than a Function.
REPORT_KINDS = (frozenset(RATE_KINDS) | {"PAYLOAD_INFO",
                                         "PAYLOAD_CATALOGUE_STATUS"})

DEFAULT_LOG_CAPACITY = 200


class NullInterface:
    """What a run draws on when no interface is injected: nothing."""

    def note_log(self, line):
        pass

    def note_report(self, kind, when_usec, row=None, valid_usec=None):
        pass

    def note_device_heartbeat(self, when_usec):
        pass

    def tick(self, view=None, force=False):
        pass

    def resize(self, width, height):
        pass

    def toggle_freeze(self):
        return False

    def set_region(self, title, lines, soft=False):
        pass

    def remove_region(self, title):
        pass


class AnsiTerminal:
    """The real terminal: plain escape codes on a stream, no curses."""

    def __init__(self, stream):
        self._stream = stream

    def clear(self):
        self._stream.write("\x1b[H\x1b[2J")

    def move(self, row, col):
        self._stream.write("\x1b[%d;%dH" % (row + 1, col + 1))

    def write(self, text):
        self._stream.write(text)


def _runs(cells):
    """Group changed cells into per-row runs of consecutive columns, so a
    changed span is one cursor move and one write."""
    runs = []
    for cell in cells:
        if runs and runs[-1][0] == cell.row and cell.col == runs[-1][2]:
            runs[-1][2] += 1
            runs[-1][3].append(cell.char)
        else:
            runs.append([cell.row, cell.col, cell.col + 1, [cell.char]])
    return [(row, col, "".join(chars)) for row, col, _end, chars in runs]


class Panels:
    """The fixed-region renderer: five regions of its own, plus one per
    report-kind toggle, with the exchange log absorbing the rows left over so
    adding a region shrinks the log and moves nothing above it."""

    def __init__(self, terminal, clock, width=80, height=24,
                 log_capacity=DEFAULT_LOG_CAPACITY):
        self._terminal = terminal
        self._clock = clock
        self._width = width
        self._height = height
        self._log_capacity = log_capacity
        self.render_count = 0
        self._log = []
        self._extra = []
        self._shown = None
        self._rows_of = {}
        self._full_redraw = True
        self._frozen = False
        self._last_draw = None
        self._last_beat = None
        self._seen = {}

    # Notes: the model keeps moving while a frozen screen does not.

    def note_log(self, line):
        self._log.append(line)
        del self._log[:-self._log_capacity]

    def note_report(self, kind, when_usec, row=None, valid_usec=None):
        """Record one report for the panels: when the last of each kind
        arrived at each Function row, and the validity period it carried with
        it, which is what the staleness rule reads first."""
        if row is not None:
            self._seen[(kind, row)] = (when_usec, valid_usec)

    def note_device_heartbeat(self, when_usec):
        self._last_beat = when_usec

    def last_report(self, kind, row):
        """The (when_usec, valid_usec) of the last report of that kind at that
        row, or None when none ever arrived."""
        return self._seen.get((kind, row))

    def rows_for(self, kind):
        """The Function rows that report kind has arrived at, in the order it
        first arrived."""
        return [row for seen_kind, row in self._seen if seen_kind == kind]

    # Regions. The list is what the layout reads: a report-kind toggle
    # sets or removes one and nothing else knows about it.

    def set_region(self, title, lines, soft=False):
        """Add or replace a region. `lines` is the lines themselves, or a
        callable of (panels, view) the renderer re-reads on every draw, so a
        report region tracks what arrived instead of freezing at the moment
        the toggle installed it. A soft region is drawn whole or not at
        all: the tight budget drops it rather than let it squeeze others."""
        for index, spec in enumerate(self._extra):
            if spec.title == title:
                self._extra[index] = region(title, lines, soft=soft)
                return
        self._extra.append(region(title, lines, soft=soft))

    def remove_region(self, title):
        self._extra = [spec for spec in self._extra if spec.title != title]

    def region_rows(self, title):
        """The first and last screen rows the named region occupied on the
        draw that is up, or None if it never was."""
        return self._rows_of.get(title)

    # Drawing.

    def tick(self, view=None, force=False):
        """Offer a draw: coalesced to about ten hertz unless forced."""
        now = self._clock()
        if self._frozen and not force:
            return
        if (not force and self._shown is not None
                and now - self._last_draw < COALESCE_USEC):
            return
        self._render(view, now)

    def resize(self, width, height):
        self._width = width
        self._height = height
        self._full_redraw = True

    def toggle_freeze(self):
        self._frozen = not self._frozen
        return self._frozen

    def _render(self, view, now):
        regions = self._regions(view, now)
        screen = layout_regions(regions, self._width, self._height)
        self._rows_of = _rows_of(regions, self._height)
        if self._full_redraw or self._shown is None:
            self._terminal.clear()
            self._write_rows(screen)
            self._full_redraw = False
        else:
            for row, col, text in _runs(changed_cells(self._shown, screen)):
                self._terminal.move(row, col)
                self._terminal.write(text)
        self._shown = screen
        self._last_draw = now
        self.render_count += 1

    def _write_rows(self, screen):
        for row in range(screen.height):
            line = screen.row(row).rstrip()
            if line:
                self._terminal.move(row, 0)
                self._terminal.write(line)

    def _regions(self, view, now):
        log = region("exchange log", self._log, fill=True)
        extra = [region(spec.title,
                        _lines(spec.lines, self, view, now), spec.fill,
                        spec.soft)
                 for spec in self._extra]
        if view is None:
            return ([region("device panel",
                            _device_lines(self, None, now))]
                    + extra + [log])
        return [region("device panel", _device_lines(self, view, now)),
                region("Functions", _function_lines(self, view, now)),
                region("last exchange", _exchange_lines(view)),
                region("stream rates", _rate_lines(view))
                ] + extra + [log]


def _rows_of(regions, height):
    """Where each region sits on a screen of the given height: the row the
    title takes and the last row the region occupies. A soft region the
    layout drops was never on the screen and gets no rows."""
    rows = {}
    used = 0
    for spec in regions:
        if spec.soft and used + 1 + len(spec.lines) > height:
            continue
        start = used
        used += 1
        if spec.fill:
            rows.setdefault(spec.title, (start, height - 1))
            break
        used += len(spec.lines)
        rows.setdefault(spec.title, (start, used - 1))
    return rows


def _device_lines(panels, view, now):
    frozen = "  [frozen]" if panels._frozen else ""
    if view is None or view.device is None:
        return ["device unknown  no heartbeat seen  LINK DOWN" + frozen]
    address = "device sys %d comp %d" % view.device
    if panels._last_beat is None:
        return ["%s  no heartbeat  LINK DOWN%s" % (address, frozen)]
    age = now - panels._last_beat
    if age > LINK_DOWN_USEC:
        return ["%s  heartbeat %.1f s old  LINK DOWN%s"
                % (address, age / 1e6, frozen)]
    return ["%s  heartbeat %.1f s old  LINK UP%s"
            % (address, age / 1e6, frozen)]


def _lines(lines, panels, view, now):
    """A region's lines, re-read from the model when the region was set with
    a callable."""
    return list(lines(panels, view, now)) if callable(lines) else list(lines)


def report_region(kind):
    """One report kind's own region: every Function row that kind has arrived
    at, with the age of the last one and the same stale mark the Function
    table reads, so switching a kind on adds an area instead of scrolling
    what the operator was reading."""
    def lines(panels, view, now):
        rows = panels.rows_for(kind)
        if not rows:
            return ["awaiting %s" % kind]
        return ["payload %d function %d  %s"
                % (row[0], row[1],
                   _seen_text(panels.last_report(kind, row), now,
                              _installed(view, kind), label=None))
                for row in rows]
    return lines


def _function_lines(panels, view, now):
    rows = view.controls.rows()
    if not rows:
        return ["no Function rows discovered"]
    selected = view.controls.selected()
    lines = []
    for position, key in enumerate(rows, start=1):
        row = view.catalogue.rows[key]
        cursor = ">" if key == selected else " "
        lines.append("%s%d payload %d function %d  %s  %s"
                     % (cursor, position, key[0], key[1],
                        row.display_label(),
                        _seen_text(
                            panels.last_report("PAYLOAD_STATE", key), now,
                            _installed(view, "PAYLOAD_STATE"))))
    return lines


def _seen_text(last, now, installed_interval_usec, label="state"):
    """The three states one row reads, worded so each looks different from
    the others: it never reported, it is current, and it is stale past the
    limit that bound it - the report's own validity period, or twice the
    installed interval when the report carried none."""
    state = classify(None if last is None else last[0], now,
                     None if last is None else last[1],
                     installed_interval_usec)
    if state.state == NEVER:
        return NEVER
    if state.state == CURRENT:
        return ("%s " % label if label else "") + "%.1f s ago" % (
            state.age_usec / 1e6)
    return "STALE %.1f s ago past %s %s" % (
        state.age_usec / 1e6, _seconds(state.limit_usec), state.limit_source)


def _installed(view, kind):
    """The interval of the Stream rule installed on that report kind, or None
    when there is none - the second staleness reading has nothing to work on
    until a rule is on."""
    return None if view is None or view.rules is None \
        else view.rules.interval_usec(kind)


def _seconds(usec):
    return "%g s" % (usec / 1e6)


def _exchange_lines(view):
    """Always exactly three rows: the region keeps its size as the exchange
    fills in, so a status never shifts the regions below it."""
    entries = view.exchanges.entries
    if not entries:
        lines = ["nothing sent yet"]
    else:
        exchange = entries[-1]
        lines = ["%s payload %d function %d  request %d  epoch %s"
                 % (exchange.operation, exchange.payload_id,
                    exchange.function_id, exchange.request_id,
                    exchange.instance_epoch)]
        if not exchange.statuses:
            lines.append("awaiting acknowledgement")
        else:
            ack = exchange.statuses[0]
            lines.append(
                "acknowledged %s  command to ack %.1f ms host-side"
                % (ack.stage,
                   (ack.host_usec - exchange.command_usec) / 1e3))
            latest = exchange.statuses[-1]
            owner = refusal_owner(latest.result_code)
            if owner is not None:
                reads = ("refusal caused by this Client: "
                         if owner == "client"
                         else "refusal owed by the device: ")
                lines.append("%s%s %s" % (reads, latest.stage,
                                          latest.result))
            else:
                lines.append("latest stage %s %s"
                             % (latest.stage, latest.result))
    return lines + [""] * (3 - len(lines))


def _rate_lines(view):
    """One row per tracked kind - installed rate beside delivered rate and
    jitter - and, once a rule is on, the device's own bound on both. The kind
    rows are always the same count, so a rule going on or off moves only the
    exchange log below."""
    rules = view.rules
    lines = [_rate_line(kind, view) for kind in RATE_KINDS]
    if rules is not None and rules.installed:
        lines.append(TICK_NOTE)
    return lines


def _rate_line(kind, view):
    rules, cadence = view.rules, view.cadence
    installed = None if rules is None else rules.hertz(kind)
    reading = cadence.reading(kind) if cadence is not None else None
    delivered = None if reading is None else reading.delivered_hz
    jitter = None if reading is None else reading.jitter_usec
    return "%s  %s  %s  %s  n=%d" % (
        kind,
        "installed %s" % _hertz(installed, "%g Hz") if installed
        else "no rule",
        "delivered %s" % _hertz(delivered, "%.1f Hz") if delivered
        else "delivered -",
        "jitter %s" % _milliseconds(jitter) if jitter is not None
        else "jitter -",
        0 if reading is None else reading.count)


def _hertz(value, spec):
    return spec % value


def _milliseconds(usec):
    return "%.1f ms" % (usec / 1000.0)
