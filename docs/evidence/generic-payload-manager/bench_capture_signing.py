#!/usr/bin/env python3
"""Signing run: put the one signing switch on the wire.

With CONFIG_PGM_SIGNING_ENABLED=y the device signs every dialect frame it sends
and drops every inbound frame that arrives unsigned except SETUP_SIGNING, so the
bench client has to sign too or it gets silence. The key is the board layer's
`bench_secret_key` (src/main.c), which is thirty-two zero bytes because no
well-known bench key is invented for this project.

The block is thirteen bytes: a link id, a six-byte little-endian timestamp, and
six bytes of SHA-256 over the key, the frame from the STX through the message id,
the payload, the two CRC bytes and those first seven bytes. That is mirrored from
mavlink_sign_packet() in the generated headers, not from a specification.

Usage: bench_capture_signing.py
"""
import hashlib
import os
import select
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture import (CRC_EXTRA, CLIENT_COMP, CLIENT_SYS, NAMES,
                           build, cmd_long, crc_acc, decode, open_port,
                           op_request)

KEY = bytes(32)
LINK_ID = 0
IFLAG_SIGNED = 0x01
SIG_LEN = 13
STX = 0xFD

_seq = [0]
_ts = [int(time.time() * 1000000)]
NAMES_INV = {}
for k, v in NAMES.items():
    NAMES_INV.setdefault(v, k)


def pack(msgid, payload, sign):
    """One frame out. The signed form sets the flag before the CRC, because the
    CRC covers the incompatible-flags byte, and hashes the flag as set."""
    _seq[0] = (_seq[0] + 1) & 0xFF
    body = bytes([len(payload), IFLAG_SIGNED if sign else 0, 0, _seq[0],
                  CLIENT_SYS, CLIENT_COMP,
                  msgid & 0xFF, (msgid >> 8) & 0xFF, (msgid >> 16) & 0xFF])
    crc = 0xFFFF
    for b in body + payload:
        crc = crc_acc(b, crc)
    crc = crc_acc(CRC_EXTRA.get(msgid, 0), crc)
    crcb = bytes([crc & 0xFF, (crc >> 8) & 0xFF])
    if not sign:
        return bytes([STX]) + body + payload + crcb
    _ts[0] += 1
    head7 = bytes([LINK_ID]) + (_ts[0] & 0xFFFFFFFFFFFF).to_bytes(6, "little")
    digest = hashlib.sha256(
        KEY + bytes([STX]) + body + payload + crcb + head7).digest()
    return bytes([STX]) + body + payload + crcb + head7 + digest[:6]


def setup_signing():
    return pack(NAMES["SETUP_SIGNING"],
                (0).to_bytes(8, "little") + bytes([2, 190]) + KEY, False)


class Wire:
    def __init__(self, fd):
        self.fd = fd
        self.buf = b""
        self.bad = 0

    def send(self, frame):
        os.write(self.fd, frame)

    def frames(self, deadline):
        out = []
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0:
                return out
            r, _, _ = select.select([self.fd], [], [], min(rem, 0.2))
            if r:
                self.buf += os.read(self.fd, 4096)
            while True:
                i = self.buf.find(bytes([STX]))
                if i < 0:
                    self.bad += len(self.buf)
                    self.buf = b""
                    break
                if i > 0:
                    self.bad += i
                    self.buf = self.buf[i:]
                if len(self.buf) < 12:
                    break
                ln = self.buf[1]
                total = 12 + ln + (SIG_LEN if self.buf[2] & IFLAG_SIGNED else 0)
                if len(self.buf) < total:
                    break
                out.append(self.buf[:total])
                self.buf = self.buf[total:]


def crc_ok(fr):
    ln = fr[1]
    crc = 0xFFFF
    for b in fr[1:10 + ln]:
        crc = crc_acc(b, crc)
    crc = crc_acc(CRC_EXTRA.get(fr[7] | (fr[8] << 8) | (fr[9] << 16), 0), crc)
    return fr[10 + ln] == (crc & 0xFF) and fr[11 + ln] == ((crc >> 8) & 0xFF)


def sig_ok(fr):
    """Verify the thirteen-byte block the device appended."""
    ln = fr[1]
    sig = fr[12 + ln:12 + ln + SIG_LEN]
    if len(sig) != SIG_LEN:
        return False, None, None
    digest = hashlib.sha256(
        KEY + fr[0:10] + fr[10:10 + ln] + fr[10 + ln:12 + ln]
        + sig[0:7]).digest()
    return digest[:6] == sig[7:13], sig[0], int.from_bytes(sig[1:7], "little")


fd = open_port()
w = Wire(fd)
t0 = time.monotonic()
n_signed = n_unsigned = n_badsig = n_badcrc = 0
kinds = {}


def collect(window, label, show=True):
    global n_signed, n_unsigned, n_badsig, n_badcrc
    rows = []
    for fr in w.frames(time.monotonic() + window):
        mid = fr[7] | (fr[8] << 8) | (fr[9] << 16)
        name = NAMES_INV.get(mid, str(mid))
        if not crc_ok(fr):
            n_badcrc += 1
            continue
        if fr[2] & IFLAG_SIGNED:
            n_signed += 1
            ok, _lid, _ts = sig_ok(fr)
            if not ok:
                n_badsig += 1
        else:
            n_unsigned += 1
        kinds[name] = kinds.get(name, 0) + 1
        rows.append((name, decode(mid, fr[10:10 + fr[1]]), bool(fr[2] & IFLAG_SIGNED)))
    if show:
        print("\n=== %s ===" % label)
        if not rows:
            print("  (nothing on the wire in this window)")
        for name, dec, s in rows[:6]:
            print("  %-26s %s%s" % (name, dec, "" if s else "  [UNSIGNED]"))
        if len(rows) > 6:
            print("  ... %d more" % (len(rows) - 6))
    return rows


def request_report(msg_name):
    return pack(NAMES["COMMAND_LONG"],
                cmd_long(512, NAMES[msg_name], 0, 0, 0), True)


time.sleep(0.15)
collect(1.0, "backlog on open (already signed if the switch is on)")

# The handshake the dialect allows unsigned.
w.send(setup_signing())
print("\nSETUP_SIGNING sent unsigned with the all-zero bench key")

collect(1.5, "signed requests after the handshake", show=False)
collect(1.8, "signed REQUEST_MESSAGE for PAYLOAD_INFO", show=False)
w.send(request_report("PAYLOAD_INFO"))
collect(1.8, "signed REQUEST_MESSAGE for PAYLOAD_CATALOGUE_STATUS", show=False)
w.send(request_report("PAYLOAD_CATALOGUE_STATUS"))
collect(1.8, "signed ARM of Function 1", show=False)
_req = int(time.time() * 1000) & 0x3FFFFFFF
w.send(pack(NAMES["PAYLOAD_OPERATION_REQUEST"],
            op_request(15, 11, 1, 1, _req), True))

print("\n=== the rule: an unsigned frame other than SETUP_SIGNING is dropped ===")
# Catalogue status is the honest probe for this: it is never streamed and nothing
# changes it, so a report of it in the window can only be an answer to this pull.
# (An earlier cut of this test used PAYLOAD_STATE and read the previous ARM's late
# reports as an answer, which proved nothing.)
collect(2.5, "quiet drain before the rule test", show=False)
w.send(pack(NAMES["COMMAND_LONG"],
            cmd_long(512, NAMES["PAYLOAD_CATALOGUE_STATUS"], 0, 0, 0), False))
neg = collect(2.0, "unsigned catalogue pull only (expect silence)", show=False)
neg_ans = [r for r in neg if r[0] == "PAYLOAD_CATALOGUE_STATUS"]
w.send(pack(NAMES["COMMAND_LONG"],
            cmd_long(512, NAMES["PAYLOAD_CATALOGUE_STATUS"], 0, 0, 0), True))
pos = collect(2.0, "same pull signed (expect an answer)", show=False)
pos_ans = [r for r in pos if r[0] == "PAYLOAD_CATALOGUE_STATUS"]

print("\n################ SUMMARY ################")
print("capture span: %.1f s" % (time.monotonic() - t0))
print("inbound frames: %d signed, %d unsigned, %d bad signature, %d bad crc"
      % (n_signed, n_unsigned, n_badsig, n_badcrc))
print("kinds: %s" % dict(sorted(kinds.items())))
print("unsigned catalogue pull answered?   %s  %s"
      % (bool(neg_ans), [a[1] for a in neg_ans[:1]]))
print("signed catalogue pull answered?     %s  %s"
      % (bool(pos_ans), [a[1] for a in pos_ans[:1]]))
os.close(fd)
