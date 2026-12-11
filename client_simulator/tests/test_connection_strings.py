"""The connection string: the one argument that points the tool at a Bench
link node or at a foreign implementation's network endpoint, so an
integrator needs no serial cable (story 45). The forms follow pymavlink's
mavutil - the retired stub used serial:///dev/...:115200 - and a run
with nothing named keeps the serial node auto-discovery and the held
port message naming the capture harness.
"""
import io
import socket
import tempfile
import unittest

from bench_client import client_sim
from bench_client.transport import (Connection, FakeLink, LinkBusy, LinkNotFound,
                       endpoint_link, open_connection)
from wiretest import from_device, heartbeat, payload_info


class RecordingOpener:
    """Stands in for opening a real device or socket; records what it was
    asked to open and hands back a fake link."""

    def __init__(self, error=None):
        self.calls = []
        self.error = error
        self.link = FakeLink([])

    def __call__(self, *args):
        if self.error:
            raise Exception(self.error)
        self.calls.append(args[0] if len(args) == 1 else args)
        return self.link


class SerialStrings(unittest.TestCase):
    def test_the_serial_scheme_names_the_node_and_the_baud(self):
        opener = RecordingOpener()
        open_connection("serial:///dev/cu.usbmodem2101:115200",
                        opener=opener)
        self.assertEqual(opener.calls, [("/dev/cu.usbmodem2101", 115200)])

    def test_a_bare_node_is_a_serial_link_at_the_default_baud(self):
        opener = RecordingOpener()
        open_connection("/dev/cu.usbmodem2101", opener=opener)
        self.assertEqual(opener.calls, [("/dev/cu.usbmodem2101", 115200)])

    def test_a_bare_node_can_carry_its_baud(self):
        opener = RecordingOpener()
        open_connection("/dev/cu.usbmodem2101:921600", opener=opener)
        self.assertEqual(opener.calls, [("/dev/cu.usbmodem2101", 921600)])

    def test_nothing_named_discovers_the_serial_node(self):
        opener = RecordingOpener()
        open_connection(None, opener=opener,
                        names=["/dev/cu.usbmodem2101",
                               "/dev/cu.usbmodem101"])
        self.assertEqual(opener.calls, [("/dev/cu.usbmodem101", 115200)])

    def test_a_held_endpoint_still_names_the_capture_harness(self):
        opener = RecordingOpener("Resource busy: /dev/cu.usbmodem2101")
        with self.assertRaises(LinkBusy) as caught:
            open_connection("/dev/cu.usbmodem2101", opener=opener)
        self.assertIn("capture harness", str(caught.exception))
        self.assertIn("/dev/cu.usbmodem2101", str(caught.exception))

    def test_an_unknown_scheme_fails_clearly(self):
        with self.assertRaises(LinkNotFound) as caught:
            open_connection("carrier:///sky:1", opener=RecordingOpener())
        self.assertIn("carrier", str(caught.exception))


class EndpointStrings(unittest.TestCase):
    def opened(self, text):
        opener = RecordingOpener()
        open_connection(text, opener=opener)
        return opener.calls[0]

    def test_udp_waits_for_a_foreign_peer_on_a_port(self):
        self.assertEqual(self.opened("udp:14550"),
                         Connection("udp", None, 14550))

    def test_udpout_names_the_peer_to_send_to(self):
        self.assertEqual(self.opened("udpout:192.168.1.10:14551"),
                         Connection("udpout", "192.168.1.10", 14551))

    def test_tcp_connects_out_to_a_peer(self):
        self.assertEqual(self.opened("tcp:192.168.1.10:5760"),
                         Connection("tcp", "192.168.1.10", 5760))

    def test_an_endpoint_without_a_port_keeps_the_customary_one(self):
        self.assertEqual(self.opened("tcp:192.168.1.10"),
                         Connection("tcp", "192.168.1.10", 5760))

    def test_tcpin_waits_for_a_peer_to_connect(self):
        self.assertEqual(self.opened("tcpin:5770"),
                         Connection("tcpin", None, 5770))


class IPv6EndpointStrings(unittest.TestCase):
    """udp6: and tcp6: split host and port on the last colon, so a bare
    IPv6 address needs no brackets and a link-local %scope suffix rides
    with the host (story 5)."""

    def opened(self, text):
        opener = RecordingOpener()
        open_connection(text, opener=opener)
        return opener.calls[0]

    def test_udp6_splits_host_and_port_on_the_last_colon(self):
        self.assertEqual(self.opened("udp6:fe80::1%en0:14550"),
                         Connection("udp6", "fe80::1%en0", 14550))

    def test_tcp6_dials_the_address_and_port_it_names(self):
        self.assertEqual(self.opened("tcp6:2001:db8::5:5760"),
                         Connection("tcp6", "2001:db8::5", 5760))

    def test_a_bare_ipv6_without_a_port_keeps_the_customary_one(self):
        self.assertEqual(self.opened("udp6:fe80::1"),
                         Connection("udp6", "fe80::1", 14550))
        self.assertEqual(self.opened("tcp6:fe80::1%en0"),
                         Connection("tcp6", "fe80::1%en0", 5760))

    def test_udp6_opens_the_socket_on_inet6(self):
        link = endpoint_link(Connection("udp6", "fe80::1%en0", 0))
        try:
            self.assertEqual(link._socket.family, socket.AF_INET6)
        finally:
            link.close()

    def test_tcp6_dials_a_real_loopback_listener(self):
        # The hand-picked family of the connect path, proven on a socket:
        # dial the tcp6 form of parse_connection to a ::1 listener (the
        # scheme's colon plus the address's own ::) and echo one byte each
        # way.
        server = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)
        server.bind(("::1", 0))
        server.listen(1)
        server.settimeout(5.0)
        try:
            link = open_connection("tcp6:::1:%d" % server.getsockname()[1])
            try:
                peer, _addr = server.accept()
                try:
                    link.write(b"z")
                    self.assertEqual(peer.recv(1), b"z")
                    peer.sendall(b"z")
                    echo = None
                    for _ in range(20):  # the link reads on a 50 ms timeout
                        echo = link.read()
                        if echo:
                            break
                    self.assertEqual(echo, b"z")
                finally:
                    peer.close()
            finally:
                link.close()
        finally:
            server.close()


class TheCommandLine(unittest.TestCase):
    def test_the_connection_string_is_positional(self):
        inbound = [from_device(heartbeat()), None,
                   from_device(payload_info(payload_id=12, function_id=1,
                                            function_label=b"release")),
                   None]
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as run_dir:
            status = client_sim.main(["udp:14550", "--interactive",
                                      "--run-dir", run_dir],
                                     out=out, link=FakeLink(inbound),
                                     keys=["q"])
        self.assertEqual(status, 0)
        self.assertIn("run summary:", out.getvalue())

    def test_the_help_epilog_lists_every_connection_form(self):
        help_text = client_sim.build_parser().format_help()
        for form in ("serial:///dev/cu.usbmodem2101:115200",
                     "/dev/cu.usbmodem2101",
                     "udp:14550",
                     "udpout:192.168.1.10:14551",
                     "tcp:192.168.1.10:5760",
                     "tcpin:5770",
                     "udp6:fe80::1%en0:14550",
                     "tcp6:fe80::1%en0:5760"):
            self.assertIn(form, help_text)


if __name__ == "__main__":
    unittest.main()
