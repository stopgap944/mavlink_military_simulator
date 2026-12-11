"""Bench link transports. The session seam talks to a link object only:
read() returns a chunk of bytes or None when the link is idle, write() takes
one packed frame. The serial driver, the network endpoint and the fake link
sit on either side.

The connection string names where the Bench link is. The forms follow
pymavlink's mavutil - the retired stub used serial:///dev/...:115200 - so
an integrator points the same tool at a foreign implementation over the
network with no serial cable (story 45):

    serial:///dev/cu.usbmodem2101:115200   the node and its baud
    /dev/cu.usbmodem2101[:115200]          the same, unschemed
    udp:14550                              answer whichever peer speaks
    udpout:192.168.1.10:14551              speak to one fixed peer
    tcp:192.168.1.10:5760                  connect out to a peer
    tcpin:5770                             wait for a peer to connect
    udp6:fe80::1%en0:14550                 UDP over IPv6, %scope optional
    tcp6:fe80::1%en0:5760                  TCP over IPv6, %scope optional

The host and port of a network endpoint split on the last colon, so an
IPv6 address needs no brackets; a bare address (no port) keeps the
customary one. The 6-schemes open AF_INET6 sockets.

Nothing named keeps the serial node auto-discovery at the default baud.
"""
import glob
import queue
import threading
from collections import namedtuple

PORT_GLOB = "/dev/cu.usbmodem*"
DEFAULT_BAUD = 115200

# The endpoint kinds and the port each one keeps when the string names
# none - mavutil's own defaults: UDP speaks on 14550, TCP on 5760.
ENDPOINT_KINDS = ("udp", "udpout", "tcp", "tcpin", "udp6", "tcp6")
DEFAULT_ENDPOINT_PORT = {"udp": 14550, "udpout": 14550,
                         "tcp": 5760, "tcpin": 5760,
                         "udp6": 14550, "tcp6": 5760}

Connection = namedtuple("Connection", ("kind", "address", "port"))


class LinkNotFound(Exception):
    pass


class LinkBusy(Exception):
    pass


def discover_port(names=None):
    """Find the Bench link node. macOS renames the CDC-ACM node after a
    re-flash, so the node is globbed, never hardcoded."""
    if names is None:
        names = sorted(glob.glob(PORT_GLOB))
    if not names:
        raise LinkNotFound(
            "no Bench link node found on %s; is the board plugged in?" % PORT_GLOB)
    return sorted(names)[0]


class FakeLink:
    """A Bench link made of preloaded frames for the session seam.

    inbound is a list of frame bytes; None marks the link going idle, which
    is how a run advances from one phase or key press to the next. A
    exhausted link reads idle forever. Everything written arrives in .sent.
    """

    def __init__(self, inbound=None):
        self._inbound = list(inbound or [])
        self.sent = []

    def read(self):
        if not self._inbound:
            return None
        chunk = self._inbound.pop(0)
        return None if chunk is None else bytes(chunk)

    def write(self, frame):
        self.sent.append(bytes(frame))

    def close(self):
        pass


class SerialLink:
    """The real Bench link over pyserial."""

    def __init__(self, port, baud=DEFAULT_BAUD):
        import serial
        self.port = port
        self._serial = serial.Serial(port, baud, timeout=0.05)

    def read(self):
        data = self._serial.read(1)
        if not data:
            return None
        data += self._serial.read(self._serial.in_waiting)
        return data

    def write(self, frame):
        self._serial.write(frame)
        self._serial.flush()

    def close(self):
        self._serial.close()


def open_port(port, baud=DEFAULT_BAUD, opener=None):
    """Open the Bench link, translating a held port into a named failure.

    opener is the serial constructor, injectable so the failure path is
    testable without a port.
    """
    try:
        return SerialLink(port, baud) if opener is None else opener(port,
                                                                    baud)
    except Exception as exc:
        if "busy" in str(exc).lower():
            raise LinkBusy(
                "Bench link %s is held by another process - the usual "
                "suspect is the capture harness; close it and retry." % port)
        raise


def parse_connection(text=None, baud=DEFAULT_BAUD):
    """A connection string into a Connection(kind, address, port). The
    module docstring lists the forms; nothing named is a serial Bench
    link with its node auto-discovered."""
    if not text:
        return Connection("serial", None, baud)
    scheme, sep, rest = text.partition("://")
    if sep:
        if scheme != "serial":
            raise LinkNotFound("unrecognised link scheme '%s' in the "
                               "connection string %s" % (scheme, text))
        node, colon, tail = rest.rpartition(":")
        if colon and tail.isdigit():
            return Connection("serial", node, int(tail))
        return Connection("serial", rest, baud)
    kind, colon, rest = text.partition(":")
    if kind in ENDPOINT_KINDS:
        address, colon, port = rest.rpartition(":")
        # Host and port split on the last colon. An IPv6 address carries its
        # own colons: a host part left ending in ':' means the split fell
        # inside the address, so the whole rest is the address and the
        # customary port stands.
        if colon and not address.endswith(":"):
            return Connection(kind, address or None,
                              int(port) if port.isdigit()
                              else DEFAULT_ENDPOINT_PORT[kind])
        if rest.isdigit():
            return Connection(kind, None, int(rest))
        return Connection(kind, rest or None,
                          DEFAULT_ENDPOINT_PORT[kind])
    node, colon, tail = text.rpartition(":")
    if colon and tail.isdigit():
        return Connection("serial", node, int(tail))
    return Connection("serial", text, baud)


def open_connection(text=None, baud=DEFAULT_BAUD, opener=None, names=None):
    """Open the link a connection string names.

    opener stands in for the real open: the serial constructor for a
    serial connection (node, baud), an endpoint constructor for a
    network one (the Connection), injectable so both failure paths are
    testable without a device or a socket.
    """
    conn = parse_connection(text, baud)
    if conn.kind == "serial":
        port = conn.address or discover_port(names)
        return open_port(port, conn.port, opener)
    if opener is not None:
        return opener(conn)
    return endpoint_link(conn)


def endpoint_link(conn):
    """The real network half of the Bench link, thin as the serial one."""
    if conn.kind in ("udp", "udpout", "udp6"):
        return UDPLink(conn.kind, conn.address, conn.port)
    return TCPLink(conn.kind, conn.address, conn.port)


class UDPLink:
    """A Bench link over UDP. Whichever peer last spoke is the one the
    next frame answers - a point-to-point wire like the serial link;
    udpout fixes the peer from the start."""

    def __init__(self, kind, address, port):
        import socket
        self._socket = socket.socket(
            socket.AF_INET6 if kind == "udp6" else socket.AF_INET,
            socket.SOCK_DGRAM)
        self._socket.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._socket.bind(("", port))
        self._socket.settimeout(0.05)
        self._destination = ((address, port)
                             if kind == "udpout" and address else None)

    def read(self):
        import socket
        try:
            data, peer = self._socket.recvfrom(4096)
        except socket.timeout:
            return None
        if not data:
            return None
        self._destination = peer
        return data

    def write(self, frame):
        if self._destination is not None:
            self._socket.sendto(bytes(frame), self._destination)

    def close(self):
        self._socket.close()


class TCPLink:
    """A Bench link over TCP: tcp connects out, tcpin waits once for a
    peer to connect."""

    def __init__(self, kind, address, port):
        import socket
        family = (socket.AF_INET6 if kind == "tcp6" else socket.AF_INET)
        if kind == "tcpin":
            server = socket.socket(family, socket.SOCK_STREAM)
            server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            server.bind(("", port))
            server.listen(1)
            self._socket, _peer = server.accept()
            server.close()
        else:
            # connect through the family the scheme picked, so a name that
            # carries both families still dials over the one asked for.
            self._socket = socket.socket(family, socket.SOCK_STREAM)
            self._socket.settimeout(5.0)
            self._socket.connect((address, port))
        self._socket.settimeout(0.05)

    def read(self):
        import socket
        try:
            data = self._socket.recv(4096)
        except socket.timeout:
            return None
        return data or None

    def write(self, frame):
        self._socket.sendall(bytes(frame))

    def close(self):
        self._socket.close()


class ThreadedReaderLink:
    """The real Bench link's two threads in one wrapper: a reader thread
    takes frames off the wrapped link and puts them on a queue, and the
    run's own thread reads keys, applies the queue, and owns every send.
    A send lock guards the wrapped link so a keystroke can never
    interleave with a report mid-frame.

    The wrapper lives outside the session seam: a seam test hands the run
    a fake link directly and never sees the thread, the queue or the
    lock. read() answers from the queue and reports idle - None - when
    the queue has held nothing for its own short timeout, which is what
    keeps the run's loop stepping while the link is quiet."""

    def __init__(self, inner, idle_timeout_sec=0.05):
        self._inner = inner
        self._idle_timeout_sec = idle_timeout_sec
        self._frames = queue.Queue()
        self._send_lock = threading.Lock()
        self._stop = threading.Event()
        self._reader = threading.Thread(target=self._read_loop,
                                        daemon=True)
        self._reader.start()

    def _read_loop(self):
        while not self._stop.is_set():
            chunk = self._inner.read()
            if chunk is not None:
                self._frames.put(chunk)
            else:
                self._stop.wait(0.001)

    def read(self):
        try:
            return self._frames.get(timeout=self._idle_timeout_sec)
        except queue.Empty:
            return None

    def write(self, frame):
        with self._send_lock:
            self._inner.write(frame)

    def close(self):
        self._stop.set()
        self._reader.join(timeout=1.0)
        self._inner.close()
