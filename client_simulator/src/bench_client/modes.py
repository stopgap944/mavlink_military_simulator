"""The run modes: what the entry point dispatches to once it has a link.

A scripted run replays a key script with inline expectations. It draws the
interface when its output is a terminal, because then there is someone
watching, and prints the exit report alone when it is not, because then the
output is a log someone reads afterwards.

The unattended startup mode keeps the name the pre-revert startup client
used - a bare invocation, no mode flag - so the evidence written against that
command still runs it. It asserts rather than prints what it saw, because
nobody is watching: no link, no clock echo, or a clock reply aimed at
someone else all end the run non-zero.

The interactive mode is the one the operator holds open: it draws the
interface and reads one key at a time, pumping the link in between so a
report lands while nobody is pressing anything.

The offline self-check needs no link at all, so it is not here - it is
`selfcheck.py`, and it runs before anything opens a port.
"""
import shutil
import sys

from bench_client.clock import realtime_usec
from bench_client.iface import AnsiTerminal, NullInterface, Panels
from bench_client import script
from bench_client import session

# The size assumed for an output that is a terminal but reports no size.
FALLBACK_SIZE = (80, 24)

# The CSI length at which the raw key reader yields rather than holds: real
# sequences are a handful of bytes, so this only bounds a run of parameter
# bytes that never ends.
CSI_MAX_LEN = 16


class Quiet:
    """A commentary sink that keeps nothing: the mode a run prints its running
    commentary to when its output is a pipe rather than a terminal."""

    def write(self, text):
        return None


def terminal_size():
    """The size to lay the regions out into."""
    columns, lines = shutil.get_terminal_size(fallback=FALLBACK_SIZE)
    return columns, lines


def drawing(out, clock, interface=None):
    """The interface a run draws when its output is a terminal: the fixed
    regions written straight to that output, unless the caller brought its
    own."""
    if interface is not None:
        return interface
    width, height = terminal_size()
    return Panels(AnsiTerminal(out), clock, width=width, height=height)


def startup_readings(result):
    """The readings the unattended run asserts rather than prints: that the
    Bench link answered at all, that a clock reply echoed a marker this Client
    asked, that the answers it read named it as the requester, and that they
    came from the component the probes addressed.

    The clock readings are the ones a startup chain cannot leave unasked: a
    reply that echoes nothing asked, that names some other requester, or that
    comes from some other component means the offset on screen belongs to
    another Client.
    """
    sync = result.timesync
    if result.silent:
        link = ("link", False, "nothing arrived on the Bench link")
    else:
        link = ("link", True, "device sys %d comp %d answered"
                % (result.device[0], result.device[1]))
    if sync.answers:
        echo = ("clock-echo", True, "%d replies echoed a marker this Client "
                                    "asked" % sync.answers)
    else:
        reasons = sync.reject_reasons()
        echo = ("clock-echo", False,
                reasons[0] if reasons else "no TIMESYNC answer came back")
    if sync.answers and sync.TARGET not in sync.rejections:
        target = ("clock-target", True,
                  "%d answers named requester sys %d comp %d"
                  % (sync.answers, sync.requester[0], sync.requester[1]))
    else:
        target = ("clock-target", False,
                  sync.rejections.get(sync.TARGET)
                  or "no reply was read as an answer")
    if sync.answers and sync.SOURCE not in sync.rejections:
        source = ("clock-source", True,
                  "%d answers came from the component each probe addressed"
                  % sync.answers)
    else:
        source = ("clock-source", False,
                  sync.rejections.get(sync.SOURCE)
                  or "no reply was read as an answer")
    return [link, echo, target, source]


def startup(link, out, clock=None, run_dir=None,
            sys_id=session.DEFAULT_SYS_ID, comp_id=session.DEFAULT_COMP_ID,
            interface=None, session_id=session.DEFAULT_SESSION_ID):
    """Run the startup chain unattended and assert what it saw.

    The name is the one the startup client has always answered to, so the
    evidence written against a bare invocation still runs against this build:
    no mode flag, no keys, no screen - greet the device, run the discovery
    sequence, run the clock burst, then hold or fail.
    """
    clock = clock or realtime_usec
    result = session.run(link=link, keys=(session.WAIT,), clock=clock, out=out,
                         run_dir=run_dir, sys_id=sys_id, comp_id=comp_id,
                         interface=interface or NullInterface(),
                         session_id=session_id)
    readings = startup_readings(result)
    for name, held, detail in readings:
        out.write("startup assertion %s: %s - %s\n"
                  % (name, "held" if held else "FAILED", detail))
    failed = [name for name, held, _detail in readings if not held]
    if failed:
        out.write("== startup FAILED: %s - %d of %d assertions did not hold\n"
                  % (", ".join(failed), len(failed), len(readings)))
        return result._replace(exit_status=1)
    out.write("== startup complete: %d assertions held\n" % len(readings))
    return result


def watches_resize(keys, interface, size_reader):
    """Check the terminal size before each key is handled and tell the
    interface when it moved, so the step's own draw is the one re-layout
    and full redraw. A per-loop read rather than a signal handler: the
    key reader's short timeout already bounds the delay, and nothing from
    outside the run reaches into it."""
    last = size_reader()
    for key in keys:
        size = size_reader()
        if size != last:
            interface.resize(size[0], size[1])
            last = size
        yield key


def interactive(link, out, keys=None, clock=None, run_dir=None,
                sys_id=session.DEFAULT_SYS_ID, comp_id=session.DEFAULT_COMP_ID,
                interface=None, size_reader=None,
                session_id=session.DEFAULT_SESSION_ID):
    """Hold the session open for an operator: draw the interface, send one
    thing per key press, and keep pumping the Bench link in between so a
    report lands while nobody is pressing anything.

    The terminal size is watched between keys when the run owns the key
    source - or when the caller brings a size reader of its own - so a
    resize costs one re-layout and one full redraw, story 25's criterion.
    """
    clock = clock or realtime_usec
    interface = drawing(out, clock, interface)
    if keys is None:
        keys = TerminalKeys()
        if size_reader is None:
            size_reader = terminal_size
    if size_reader is not None:
        keys = watches_resize(keys, interface, size_reader)
    return session.run(
        link=link, keys=keys, clock=clock, out=out, run_dir=run_dir,
        sys_id=sys_id, comp_id=comp_id, interface=interface,
        commentary=out, session_id=session_id)


class TerminalKeys:
    """The keys an operator presses, one at a time.

    At a terminal the keys come raw and with a short timeout, so an idle
    keyboard hands back the idle step and the run pumps its link rather than
    sitting still. A stream that is not a terminal - keys piped in - is read
    as it arrives and ends with it.
    """

    def __init__(self, stream=None, timeout_sec=0.05):
        self._stream = sys.stdin if stream is None else stream
        self._timeout_sec = timeout_sec

    def __iter__(self):
        try:
            at_a_terminal = self._stream.isatty()
        except (AttributeError, ValueError):
            at_a_terminal = False
        if not at_a_terminal:
            for line in iter(self._stream.readline, ""):
                for key in line.strip():
                    yield key
            return
        for key in self._raw_keys():
            yield key

    def _raw_keys(self):
        """Raw single-key reads, with the terminal put back however the
        reader leaves it.

        A key event at a screen yields one character, while the legend's
        report-kind toggles are two-character tokens, so a leading '-' is
        held for the next key read: the dash waits out the idle steps for
        its kind letter, and the seam is handed the whole token (#88).
        An escape sequence is held the same way - a leading ESC, and the
        CSI and SS3 prefixes that follow it, wait for the final byte - so
        an arrow reaches the seam as one key whose letter cannot fire a
        standalone binding, and a lone ESC or half-typed prefix is
        handed over on the idle step rather than wait for bytes that
        are not coming (#93, #96). A byte that follows a held ESC and
        starts no sequence - a Meta/Option press - hands the lone ESC
        over at once and is re-processed as a fresh key, so the press
        is not swallowed (#98).
        """
        import os
        import select
        import termios
        import tty as tty_module
        fd = self._stream.fileno()
        saved = termios.tcgetattr(fd)
        try:
            tty_module.setraw(fd)
            pending = ""
            while True:
                ready, _w, _x = select.select([fd], [], [], self._timeout_sec)
                if not ready:
                    if pending.startswith("\x1b"):
                        yield pending
                        pending = ""
                    yield session.WAIT
                    continue
                key = os.read(fd, 1)
                if not key:
                    return
                key = pending + key.decode("utf-8", "replace")
                # A Meta/Option press lands as ESC and the letter in one
                # burst; the seam cannot map the glued "\x1bq", so hand the
                # lone ESC over and re-process the byte as a fresh key -
                # held on, of course, if it starts a sequence of its own,
                # the dash token among it (#98). A held dash steals a
                # sequence's ESC: an arrow's ESC glues onto the "-" as
                # "-\x1b", this lone-ESC hand-off is not taken, and the
                # bare final letter can fire a standalone binding (#100).
                if pending == "\x1b" and key not in ("\x1b[", "\x1bO"):
                    yield "\x1b"
                    key = key[1:]
                pending = ""
                # A CSI is held to its final byte (ECMA-48 0x40-0x7E) so a
                # modified arrow or console F-key hands the seam no bare
                # letter; "ESC [ [" is a held prefix because the console's
                # F-keys glue their final letter onto it and a bracket is
                # itself in the final-byte range.
                # shortcut: a CSI past the cap is yielded unfinished; real
                # sequences are short - upgrade to a parser if one longer
                # ever reaches the bench.
                if (key in ("-", "\x1b", "\x1b[", "\x1b[[", "\x1bO")
                        or (key.startswith("\x1b[")
                            and len(key) < CSI_MAX_LEN
                            and not 0x40 <= ord(key[-1]) <= 0x7E)):
                    pending = key
                    continue
                yield key
        finally:
            termios.tcsetattr(fd, termios.TCSADRAIN, saved)


def scripted(link, lines, out, is_terminal, clock=None, run_dir=None,
             sys_id=session.DEFAULT_SYS_ID, comp_id=session.DEFAULT_COMP_ID,
             interface=None, session_id=session.DEFAULT_SESSION_ID):
    """Replay a key script with inline expectations.

    A terminal output gets the interface and the running commentary; anything
    else gets the exit report - census, run summary, records - and nothing
    between the first line and the last, except an unmet expectation, which
    always prints.
    """
    clock = clock or realtime_usec
    if is_terminal:
        interface = drawing(out, clock, interface)
        commentary = out
    else:
        interface = NullInterface()
        commentary = Quiet()
    return script.run(link=link, lines=lines, clock=clock, out=out,
                      run_dir=run_dir, sys_id=sys_id, comp_id=comp_id,
                      interface=interface, commentary=commentary,
                      session_id=session_id)
