"""Bench link transports. The session seam talks to a link object only:
read() returns a chunk of bytes or None when the link is idle, write() takes
one packed frame. The serial driver and the fake link sit on either side.
"""
import glob

PORT_GLOB = "/dev/cu.usbmodem*"
DEFAULT_BAUD = 115200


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
        return SerialLink(port, baud) if opener is None else opener(port, baud)
    except Exception as exc:
        if "busy" in str(exc).lower():
            raise LinkBusy(
                "Bench link %s is held by another process - the usual "
                "suspect is the capture harness; close it and retry." % port)
        raise
