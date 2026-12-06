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

from clock import realtime_usec
from iface import AnsiTerminal, NullInterface, Panels
import script
import session

# The size assumed for an output that is a terminal but reports no size.
FALLBACK_SIZE = (80, 24)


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


def scripted(link, lines, out, is_terminal, clock=None, run_dir=None,
             sys_id=session.DEFAULT_SYS_ID, comp_id=session.DEFAULT_COMP_ID,
             interface=None):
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
                      interface=interface, commentary=commentary)
