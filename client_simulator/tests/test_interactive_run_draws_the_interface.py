"""The interactive run: the mode an operator holds open. It draws the
interface, drives one thing per key press, keeps pumping the Bench link
between presses so a report lands while nobody is typing, and ends on q.
"""
import io
import itertools
import os
import pty
import tempfile
import unittest

from bench_client import modes
from bench_client import session
from bench_client.clock import SteppedClock
from bench_client.iface import Panels
from bench_client.keymap import Action, lookup
from bench_client.transport import FakeLink
from wiretest import (RecordingTerminal, decode, from_device, heartbeat,
                      payload_info, payload_state)

REGIONS = ("-- device panel", "-- Functions", "-- last exchange",
           "-- stream rates", "-- exchange log")


def inbound_with_states(states=1):
    frames = [from_device(heartbeat()), None,
              from_device(payload_info(payload_id=12, function_id=1,
                                       function_label=b"release")), None]
    for sequence in range(1, states + 1):
        frames.append(from_device(
            payload_state(12, 1, report_sequence=sequence)))
    return frames


def interactive_run(keys, inbound=None, width=80, height=24):
    terminal = RecordingTerminal()
    clock = SteppedClock(start=0, step=0)
    with tempfile.TemporaryDirectory() as run_dir:
        out = io.StringIO()
        result = modes.interactive(
            FakeLink(inbound_with_states() if inbound is None else inbound),
            out, keys=keys, clock=clock, run_dir=run_dir,
            interface=Panels(terminal, clock=clock, width=width,
                             height=height))
    return result, out.getvalue(), terminal


class AnInteractiveRun(unittest.TestCase):
    def setUp(self):
        self.result, self.out, self.terminal = interactive_run(
            ["1", "T", session.WAIT, "q"])

    def test_the_interface_is_drawn(self):
        for title in REGIONS:
            self.assertIn(title, self.terminal.text())

    def test_a_key_press_sends_one_thing(self):
        sent = [msg.get_type() for msg in decode(self.result.sent)]
        self.assertEqual(sent.count("PAYLOAD_OPERATION_REQUEST"), 1)

    def test_the_link_keeps_pumping_between_presses(self):
        # The idle step between presses lets the state report in, and the
        # Function row rewrites to show it arrived.
        self.assertIn("state 0.0 s ago", self.terminal.text())

    def test_the_run_ends_on_q(self):
        self.assertEqual(self.result.exit_status, 0)

    def test_the_exit_report_closes_the_run(self):
        self.assertIn("run summary:", self.out)
        self.assertIn("message kinds seen (count):", self.out)


class TheLayoutHoldsOnASmallTerminal(unittest.TestCase):
    def setUp(self):
        self.result, _out, self.terminal = interactive_run(
            ["q"], inbound_with_states(), width=60, height=14)

    def test_every_region_still_fits(self):
        for title in REGIONS:
            self.assertIn(title, self.terminal.text())

    def test_nothing_is_written_below_the_last_row(self):
        rows = [event[1] for event in self.terminal.events
                if event[0] == "move"]
        self.assertTrue(rows)
        self.assertLessEqual(max(rows), 13)


class TheBudgetIsThisTight(unittest.TestCase):
    """Not a mode behaviour, but the layout budget this ticket was told not to
    grow: on a fourteen-row terminal the row the stream rates region adds when
    a rule is on takes the last row, and the exchange log - which absorbs
    whatever is left over - is left with none. Reported as a finding against
    the panel ticket, pinned here so the fix is noticed."""

    def setUp(self):
        # The state rule on: the rates region grows by the device's own bound
        # row, which is the most the fixed regions ever take.
        _result, _out, self.terminal = interactive_run(
            ["r", "q"], inbound_with_states(), width=60, height=14)

    def test_the_four_regions_above_the_log_still_fit(self):
        for title in REGIONS[:4]:
            self.assertIn(title, self.terminal.text())

    def test_the_log_is_the_region_that_has_to_go(self):
        self.assertNotIn("-- exchange log", self.terminal.text())


class KeysOffAStream(unittest.TestCase):
    def test_a_piped_key_stream_is_read_one_key_at_a_time(self):
        self.assertEqual(list(modes.TerminalKeys(io.StringIO("1Tq"))),
                         ["1", "T", "q"])


class KeysOffARawTerminal(unittest.TestCase):
    """The raw key reader at a screen (#88): one key event yields one
    character, so a leading dash is held for the next key read and the
    seam is handed the whole -i/-r/-n/-m token - the same token
    test_report_kind_toggles drives through the seam from the scripted
    path. An escape sequence is held the same way (#93), so an arrow
    cannot fire a standalone letter binding. A pty stands in for the
    screen, the master side being what the operator's fingers write; the
    keys go in only once raw mode is on, because setting it flushes
    whatever was written first.
    """

    def raw_keys(self, written):
        master, slave = pty.openpty()
        stream = os.fdopen(slave, "rb")
        # Registered first so the stream is closed last: a reader left
        # suspended still restores its terminal on the open fd.
        self.addCleanup(stream.close)
        self.addCleanup(os.close, master)
        keys = iter(modes.TerminalKeys(stream, timeout_sec=0.01))
        self.assertEqual(next(keys), session.WAIT)  # raw mode is on
        os.write(master, written)
        return keys, master

    def test_a_dash_plus_a_kind_letter_is_one_key_event(self):
        keys, _master = self.raw_keys(b"1-iq")
        self.assertEqual(list(itertools.islice(keys, 3)), ["1", "-i", "q"])

    def test_the_whole_dash_rung_reaches_the_seam_as_its_toggle_action(self):
        keys, _master = self.raw_keys(b"-i-r-n-m")
        actions = [lookup(key) for key in itertools.islice(keys, 4)]
        self.assertEqual(actions, [
            Action("report-toggle", kind) for kind in
            ("PAYLOAD_INFO", "PAYLOAD_RESOURCE", "PAYLOAD_INHIBIT",
             "PAYLOAD_MEASUREMENT")])

    def test_the_dash_waits_out_the_idle_steps_for_its_letter(self):
        keys, master = self.raw_keys(b"-")
        # The idle steps keep flowing - the link keeps pumping - while the
        # dash waits for its kind letter, however long the operator takes.
        self.assertEqual(next(keys), session.WAIT)
        os.write(master, b"i")
        self.assertEqual(next(keys), "-i")

    def test_a_csi_arrow_is_one_key_event_the_seam_cannot_misread(self):
        # #93: the seam sees the assembled key, never the bare "A" that
        # would fire ARM, and the q after it is still its own key.
        keys, _master = self.raw_keys(b"\x1b[Aq")
        self.assertEqual(list(itertools.islice(keys, 2)), ["\x1b[A", "q"])
        self.assertIsNone(lookup("\x1b[A"))

    def test_an_ss3_arrow_is_one_key_event_the_seam_cannot_misread(self):
        # The application-cursor-mode form of the same arrow.
        keys, _master = self.raw_keys(b"\x1bOAq")
        self.assertEqual(list(itertools.islice(keys, 2)), ["\x1bOA", "q"])
        self.assertIsNone(lookup("\x1bOA"))

    def test_a_modified_csi_arrow_is_one_key_event_the_seam_cannot_misread(self):
        # #97: Ctrl/Shift arrows carry parameters and still end on a final
        # byte, so the whole sequence is one key and its trailing "A"
        # cannot fire ARM on its own.
        keys, _master = self.raw_keys(b"\x1b[1;5Aq")
        self.assertEqual(list(itertools.islice(keys, 2)), ["\x1b[1;5A", "q"])
        self.assertIsNone(lookup("\x1b[1;5A"))

    def test_a_console_f1_is_one_key_event_the_seam_cannot_misread(self):
        # #97: the Linux console sends F1 as ESC [ [ A; the second bracket
        # is inside the final-byte range, so it is held as a prefix and the
        # final "A" reaches the seam glued to it, never as a bare ARM.
        keys, _master = self.raw_keys(b"\x1b[[Aq")
        self.assertEqual(list(itertools.islice(keys, 2)), ["\x1b[[A", "q"])
        self.assertIsNone(lookup("\x1b[[A"))

    def test_a_csi_that_never_ends_is_released_at_the_length_cap(self):
        # #97: a run of parameter bytes that never reaches a final byte is
        # released when the held key hits the cap, so the seam is handed
        # the full 16-byte chunk rather than the reader holding bytes that
        # end only when the next real key arrives.
        keys, _master = self.raw_keys(b"\x1b[" + b"5" * 20)
        self.assertEqual(next(keys), "\x1b[" + "5" * 14)
        self.assertIsNone(lookup("\x1b[" + "5" * 14))

    def test_a_lone_escape_reaches_the_seam_as_its_own_key(self):
        # A bare ESC typed alone is handed over on the idle step rather
        # than wait forever for bytes that are not coming.
        keys, _master = self.raw_keys(b"\x1b")
        self.assertEqual(next(keys), "\x1b")

    def test_a_meta_press_is_a_lone_escape_then_its_own_letter(self):
        # #98: Option+q arrives in one burst as "\x1bq"; the seam cannot
        # map that glued key, so the lone ESC is handed over and the "q"
        # re-processed as a fresh press rather than swallowed.
        keys, _master = self.raw_keys(b"\x1bq")
        self.assertEqual(list(itertools.islice(keys, 2)), ["\x1b", "q"])

    def test_a_meta_press_before_a_dash_leaves_the_token_whole(self):
        # #98: the re-processed "-" waits for its kind letter exactly as a
        # dash on its own does (#88), so the toggle token still arrives.
        keys, _master = self.raw_keys(b"\x1b-i")
        self.assertEqual(list(itertools.islice(keys, 2)), ["\x1b", "-i"])

    def test_a_half_typed_escape_prefix_leaves_the_next_press_intact(self):
        # #96: Alt+[ holds "ESC ["; the idle step flushes the half-typed
        # prefix as its own key, and the next press is not glued onto it.
        keys, master = self.raw_keys(b"\x1b[")
        self.assertEqual(next(keys), "\x1b[")
        self.assertIsNone(lookup("\x1b["))
        self.assertEqual(next(keys), session.WAIT)
        os.write(master, b"q")
        self.assertEqual(next(keys), "q")

    def test_a_flushed_lone_escape_leaves_the_next_press_intact(self):
        # #99: the lone-ESC corner of the #96 flush - the idle step hands
        # the held ESC over and forgets it, so the reader is back pumping
        # idle steps and a press that arrives afterwards is its own key
        # rather than the glued "\x1bq" a Meta press is (#98).
        keys, master = self.raw_keys(b"\x1b")
        self.assertEqual(next(keys), "\x1b")
        self.assertEqual(next(keys), session.WAIT)
        os.write(master, b"q")
        self.assertEqual(next(keys), "q")

    def test_a_held_dash_steals_an_arrows_escape(self):
        # #99/#100: the dash waits out the idle steps for its kind letter,
        # so an arrow typed while it is held glues its ESC onto the dash
        # as "-\x1b" - #98's handoff is for a held lone ESC only - and the
        # rest of the arrow degrades to base behavior: "[" maps to nothing
        # and the bare "A" arrives as its own key, where it can fire ARM.
        keys, master = self.raw_keys(b"-")
        self.assertEqual(next(keys), session.WAIT)  # the dash is held
        os.write(master, b"\x1b[A")
        self.assertEqual(list(itertools.islice(keys, 3)), ["-\x1b", "[", "A"])
        self.assertIsNone(lookup("["))
        self.assertEqual(lookup("A"), Action("operation", "ARM"))


if __name__ == "__main__":
    unittest.main()
