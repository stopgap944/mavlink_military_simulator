"""The real Bench link runs the shape the spec's Identity and threads
section names: a reader thread takes frames off the link and puts them
on a queue, the run's own thread reads keys, applies the queue and owns
every send, and a send lock guards the link so a keystroke can never
interleave with a report mid-frame.

The wrapper sits outside the session seam - a seam test hands the run a
fake link and never sees a thread - so these assertions run at the
transport's own door: frames come up, idle still reads idle, writes all
arrive whole and never inside each other."""
import threading
import time
import unittest

from bench_client.transport import FakeLink, ThreadedReaderLink


def collect(link, count, deadline_sec=2.0):
    """Read until count chunks arrived or the deadline ran out."""
    frames = []
    deadline = time.monotonic() + deadline_sec
    while len(frames) < count and time.monotonic() < deadline:
        chunk = link.read()
        if chunk is not None:
            frames.append(chunk)
    return frames


class ReadingThroughTheThread(unittest.TestCase):
    def test_frames_come_up_off_the_link_on_the_queue(self):
        first, second = b"\xfd\x01\x00\x00\x00\x02\xbe\x01\x00", \
            b"\xfd\x02\x00\x00\x00\x02\xbe\x02\x00"
        link = ThreadedReaderLink(FakeLink([first, second]),
                                  idle_timeout_sec=0.01)
        try:
            self.assertEqual(collect(link, 2), [first, second])
        finally:
            link.close()

    def test_an_idle_link_still_reads_idle(self):
        link = ThreadedReaderLink(FakeLink([]), idle_timeout_sec=0.01)
        try:
            self.assertIsNone(link.read())
        finally:
            link.close()


class GuardLink:
    """A link that notices a second write starting inside a first one."""

    def __init__(self):
        self.sent = []
        self.interleaved = 0
        self._inside = False

    def read(self):
        return None

    def write(self, frame):
        if self._inside:
            self.interleaved += 1
        self._inside = True
        time.sleep(0.001)
        self.sent.append(bytes(frame))
        self._inside = False

    def close(self):
        pass


class WritesUnderTheSendLock(unittest.TestCase):
    def test_concurrent_sends_never_interleave_and_all_arrive_whole(self):
        guard = GuardLink()
        link = ThreadedReaderLink(guard, idle_timeout_sec=0.01)
        frames = [bytes([index]) * 4 for index in range(40)]

        def send(half):
            for frame in frames[half * 20:(half + 1) * 20]:
                link.write(frame)

        threads = [threading.Thread(target=send, args=(half,))
                   for half in (0, 1)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        link.close()
        self.assertEqual(guard.interleaved, 0)
        self.assertEqual(sorted(guard.sent), sorted(frames))


if __name__ == "__main__":
    unittest.main()
