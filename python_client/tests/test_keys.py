"""The key script: every press is routed through the key map; a press the
map does not know is reported, and q ends the run."""
import io
import tempfile
import unittest

from bench_client import session
from bench_client.transport import FakeLink


def run_session(keys):
    out = io.StringIO()
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=FakeLink([]), keys=keys,
                             clock=lambda: 0, out=out, run_dir=run_dir)
    return result, out.getvalue()


class KeyScript(unittest.TestCase):
    def test_an_unmapped_press_is_reported(self):
        _, out = run_session(("=",))
        self.assertIn("=", out)
        self.assertIn("not mapped", out)

    def test_q_ends_the_run_cleanly(self):
        result, out = run_session(("q",))
        self.assertEqual(result.exit_status, 0)


if __name__ == "__main__":
    unittest.main()
