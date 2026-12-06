"""The real terminal sits outside the session seam: plain escape codes on
a stream, no curses. Cursor positioning is owned by the tool, so the
adapter's whole job is the three requests the renderer makes.
"""
import io
import unittest

from bench_client.iface import AnsiTerminal


class AnsiEscapeCodes(unittest.TestCase):
    def setUp(self):
        self.stream = io.StringIO()
        self.terminal = AnsiTerminal(self.stream)

    def test_a_move_positions_the_cursor_rows_and_columns_counting_at_one(self):
        self.terminal.move(4, 7)
        self.assertEqual(self.stream.getvalue(), "\x1b[5;8H")

    def test_a_write_puts_its_text_down_as_it_was_handed_it(self):
        self.terminal.write("acknowledged ACCEPTED")
        self.assertEqual(self.stream.getvalue(), "acknowledged ACCEPTED")

    def test_a_clear_erases_the_screen_and_homes_the_cursor(self):
        self.terminal.clear()
        self.assertEqual(self.stream.getvalue(), "\x1b[H\x1b[2J")


if __name__ == "__main__":
    unittest.main()
