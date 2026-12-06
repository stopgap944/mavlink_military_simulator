"""Every press prints what it is about to send, before it sends it, so a
mis-press is visible before it becomes a state change.
"""
import tempfile
import unittest

from bench_client import session
from wiretest import (LogTerminal, LoggedLink, from_device, heartbeat,
                      payload_info, printed_before)


def one_function():
    return [from_device(heartbeat()), None,
            from_device(payload_info(payload_id=12, function_id=1,
                                     instance_epoch=7,
                                     function_label=b"release")),
            None]


def run_logged(inbound, keys):
    """A run whose terminal and link write into one log, so the order of a
    print against a frame on the wire is observable."""
    log = []
    terminal = LogTerminal(log)
    link = LoggedLink(log, inbound)
    with tempfile.TemporaryDirectory() as run_dir:
        result = session.run(link=link, keys=keys, clock=lambda: 0,
                             out=terminal, run_dir=run_dir)
    return result, log, terminal.printed()


class AnnounceBeforeSend(unittest.TestCase):
    def setUp(self):
        self.result, self.log, self.printed = run_logged(
            one_function(), ("T", "X"))

    def test_the_request_is_announced_before_it_goes_out(self):
        before = printed_before(self.log, "PAYLOAD_OPERATION_REQUEST")
        self.assertIn("ACTIVATE", before)
        self.assertIn("payload 12 function 1", before)
        self.assertIn("epoch 7", before)

    def test_the_announcement_names_the_request_id_the_frame_carries(self):
        before = printed_before(self.log, "PAYLOAD_OPERATION_REQUEST")
        self.assertIn("request 1", before)

    def test_the_cancel_is_announced_before_it_goes_out(self):
        before = printed_before(self.log, "PAYLOAD_OPERATION_CANCEL")
        self.assertIn("CANCEL", before)
        self.assertIn("payload 12 function 1", before)

    def test_a_press_that_sends_nothing_says_why(self):
        _, _, printed = run_logged([from_device(heartbeat()), None], ("A",))
        self.assertIn("nothing selected", printed)


if __name__ == "__main__":
    unittest.main()
