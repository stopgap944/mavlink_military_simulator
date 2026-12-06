"""Finding the Bench link node, and failing clearly when something else
already holds it."""
import unittest

from bench_client.transport import (FakeLink, LinkBusy, LinkNotFound, discover_port,
                       open_port)


class PortDiscovery(unittest.TestCase):
    def test_the_port_is_found_when_it_is_not_named(self):
        names = ["/dev/cu.usbmodem2101", "/dev/cu.usbmodem101"]
        self.assertEqual(discover_port(names=names),
                         "/dev/cu.usbmodem101")

    def test_no_node_is_a_clear_failure(self):
        with self.assertRaises(LinkNotFound) as caught:
            discover_port(names=[])
        self.assertIn("/dev/cu.usbmodem", str(caught.exception))

    def test_a_held_port_names_the_capture_harness(self):
        def busy(port, baud):
            raise Exception("could not open port %s: [Errno 16] "
                            'Resource busy: "%s"' % (port, port))

        with self.assertRaises(LinkBusy) as caught:
            open_port("/dev/cu.usbmodem2101", opener=busy)
        self.assertIn("capture harness", str(caught.exception))
        self.assertIn("/dev/cu.usbmodem2101", str(caught.exception))

    def test_other_open_failures_are_not_masqueraded(self):
        def broken(port, baud):
            raise Exception("could not open port: Permission denied")

        with self.assertRaises(Exception) as caught:
            open_port("/dev/cu.usbmodemX", opener=broken)
        self.assertNotIsInstance(caught.exception, LinkBusy)


if __name__ == "__main__":
    unittest.main()
