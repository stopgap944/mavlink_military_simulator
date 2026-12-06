"""A scripted run on a silent Bench link: an unmet expectation is not the only
way a replay fails - a link that delivered nothing proves nothing, so the run
exits non-zero even when every step's expectation held.
"""
import io
import tempfile
import unittest

from bench_client import script
from bench_client.transport import FakeLink
from wiretest import from_device, heartbeat, payload_info


def scripted_run(lines, inbound):
    with tempfile.TemporaryDirectory() as run_dir:
        out = io.StringIO()
        result = script.run(link=FakeLink(inbound), lines=lines,
                            clock=lambda: 0, out=out, run_dir=run_dir)
    return result, out.getvalue()


class SilentLink(unittest.TestCase):
    def setUp(self):
        # A step whose expectation the dead link cannot upset: with no request
        # running, cancel sends nothing, which is what the step expects.
        self.result, self.out = scripted_run(["X expect nothing"], [])

    def test_a_silent_link_exits_non_zero(self):
        self.assertNotEqual(self.result.exit_status, 0)

    def test_the_silence_is_named_as_the_link_not_as_a_slow_device(self):
        self.assertIn("not proved: nothing arrived on the Bench link",
                      self.out)


class LiveLink(unittest.TestCase):
    def setUp(self):
        inbound = [from_device(heartbeat()), None,
                   from_device(payload_info(payload_id=12, function_id=1,
                                            function_label=b"release")),
                   None]
        self.result, self.out = scripted_run(["T expect sent=ACTIVATE"],
                                             inbound)

    def test_a_link_that_answered_exits_zero(self):
        self.assertEqual(self.result.exit_status, 0)

    def test_a_link_that_answered_is_not_called_silent(self):
        self.assertNotIn("not proved", self.out)


if __name__ == "__main__":
    unittest.main()
