#!/usr/bin/env python3
"""The #33-#36 conformance round on the wire: the served catalogue's boot
surface, the Events interface, the FTP read side, and step-5 inertness.

The script adapts to the store, like bench_capture_bomb_pc.py's two modes,
because the bomb row's store holds one unit and only a fresh boot refills it:

  fresh  ARM and ACTIVATE command-detonate (fn 1), spend the unit, and catch
         the activation_completed EVENT as the change-driven reserve emits it.
  post   the unit is gone (a previous run on this boot spent it): the same
         EVENT is witnessed from the eight-deep buffer instead - a
         REQUEST_EVENT at the CURRENT_EVENT_SEQUENCE number must return that
         frame verbatim - and the step-5 gate is witnessed by arming fn 2,
         which spends nothing.

runA spent the unit and caught the EVENT live (its log holds the moment of
emission). It also found that a full-document burst - an ACK plus five
262-byte frames in one tick's flush - overruns the board's CDC-ACM transmit
buffer: the bench link dropped 197 bytes mid-burst and 2 of the 5 data frames
never arrived. That is a bench transport limit, not the protocol, so this
version finishes a truncated burst with ReadFile at the stopped offset - what
a MAVLink FTP client does - and proves the bytes were lost on the link (bad
resync bytes during the burst step) rather than silently never emitted.

Usage: python3 bench_capture_conformance_round_pc.py
"""
import itertools
import json
import struct
import sys
import time

sys.path.insert(0, __file__.rsplit("/", 1)[0])
from bench_capture_base import (CLIENT_COMP, CLIENT_SYS, DEV_COMP, DEV_SYS,
                                NAMES, OP_REQUESTER_COMP, Capture, build,
                                cmd_long, finish, header, load_row,
                                op_request, open_port, only, gaps, median)

CMD = NAMES["COMMAND_LONG"]
MAV_CMD_REQUEST_MESSAGE = 512
ARM, ACTIVATE, PROBE = 15, 60, 0
SESSION = 1
REQ_BASE = int(time.time() * 1000) & 0x3FFFFFFF

ROW, FNS = load_row("bomb")
PAYLOAD = int(ROW["payload_id"])
FN_DETONATE, FN_PROXIMITY = 1, 2
WIRE_ID = (DEV_COMP << 24) | 1  # composed activation_completed id
WIRE_ID_RAISED = (DEV_COMP << 24) | 2
WIRE_ID_CLEARED = (DEV_COMP << 24) | 3

FTP = NAMES["FILE_TRANSFER_PROTOCOL"]
FTP_OPENFILERO, FTP_READFILE, FTP_CALCFILECRC, FTP_BURSTREADFILE = 4, 5, 14, 15
FTP_TERMINATESESSION, FTP_ACK, FTP_NAK = 1, 128, 129
FTP_HDR, FTP_DATA_MAX = 12, 239
CAT_PATH = b"/payload_catalogue.json"
META_PATH = b"/COMPONENT.metadata"
EVENTS_PATH = b"/EVENTS.metadata"
FTP_SEQ = itertools.count(100)


def mavlink_crc32(data):
    """The firmware's CRC: reflected 0xEDB88320, initial 0, no final XOR."""
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xEDB88320 if crc & 1 else crc >> 1
    return crc


def req(op, fn, n, epoch=0):
    return build(NAMES["PAYLOAD_OPERATION_REQUEST"],
                 op_request(op, PAYLOAD, fn, SESSION, REQ_BASE + n,
                            instance_epoch=epoch),
                 comp_id=OP_REQUESTER_COMP)


def request_message(msg_id):
    return build(CMD, cmd_long(MAV_CMD_REQUEST_MESSAGE, msg_id, 0, 0, 0, 0.0))


def request_event(first, last):
    return build(NAMES["REQUEST_EVENT"],
                 struct.pack("<HHBB", first, last, DEV_SYS, DEV_COMP))


def ftp_frame(seqn, opcode, size, session=0, data=b"", offset=0):
    b = bytearray(3 + FTP_HDR + FTP_DATA_MAX)
    b[1], b[2] = DEV_SYS, DEV_COMP  # target system / component
    b[3], b[4] = seqn & 0xFF, (seqn >> 8) & 0xFF
    b[5], b[6], b[7], b[8] = session, opcode, size, 0
    b[11:15] = struct.pack("<I", offset)
    b[15:15 + size] = data
    return build(FTP, bytes(b))


def find_status(got, **match):
    return [(t, text, f) for t, kind, text, f, _ln in got
            if kind == "PAYLOAD_OPERATION_STATUS"
            and all(f.get(k) == v for k, v in match.items())]


def ceqs(records):
    return [r for r in records if r[1] == "CURRENT_EVENT_SEQUENCE"]


def ftp_fetch(cap, path, label):
    """OpenFileRO + BurstReadFile (+ ReadFile if the bench link cut the
    burst) + CalcFileCRC32, the house steps. Returns a dict of what the wire
    said; None if the open failed."""
    got = cap.step("%s. FTP OpenFileRO %r" % (label, path),
                   [ftp_frame(next(FTP_SEQ), FTP_OPENFILERO, len(path),
                              data=path)], 1.2)
    acks = [r for r in only(got, "FILE_TRANSFER_PROTOCOL")
            if r[3]["opcode"] == FTP_ACK and r[3]["req_opcode"] == FTP_OPENFILERO]
    if not acks:
        return None
    session, size = acks[0][3]["session"], struct.unpack(
        "<I", acks[0][3]["data"][:4])[0]
    print("   session %d, file size %d byte(s)" % (session, size))

    bad_before = cap.rd.bad
    got = cap.step("%s. FTP BurstReadFile %r, chunk %d"
                   % (label, path, FTP_DATA_MAX),
                   [ftp_frame(next(FTP_SEQ), FTP_BURSTREADFILE, FTP_DATA_MAX,
                              session=session)], 2.0)
    bad_delta = cap.rd.bad - bad_before
    ftps = only(got, "FILE_TRANSFER_PROTOCOL")
    backs = [r for r in ftps if r[3]["opcode"] == FTP_ACK
             and r[3]["req_opcode"] == FTP_BURSTREADFILE]
    remaining = (struct.unpack("<I", backs[0][3]["data"][:4])[0]
                 if backs and len(backs[0][3]["data"]) >= 4 else None)
    data_frames = [r for r in ftps if r[3]["opcode"] == FTP_BURSTREADFILE]
    blob, eof, offset_ok = b"", False, True
    for _t, _k, _x, f, _ln in data_frames:
        offset_ok = offset_ok and f["offset"] == len(blob)
        if not offset_ok:
            break
        blob += f["data"]
        if f["burst_complete"] == 1:
            eof = True
            break

    # A burst the link cut mid-frame (bad bytes during the step) is finished
    # with ReadFile at the offset the data stopped at, like the client's
    # fallback; each ReadFile answer is one frame, small enough for the link.
    fallback = 0
    while not eof and bad_delta > 0 and len(blob) < size and fallback < 12:
        want = min(FTP_DATA_MAX, size - len(blob))
        got = cap.step("%s. FTP ReadFile %r at %d (finishing the burst the "
                       "link cut)" % (label, path, len(blob)),
                       [ftp_frame(next(FTP_SEQ), FTP_READFILE, want,
                                  session=session, offset=len(blob))], 1.2)
        rs = [r for r in only(got, "FILE_TRANSFER_PROTOCOL")
              if r[3]["req_opcode"] == FTP_READFILE
              and r[3]["opcode"] in (FTP_ACK, FTP_NAK)]
        if not rs or rs[0][3]["opcode"] == FTP_NAK:
            break
        offset_ok = offset_ok and rs[0][3]["offset"] == len(blob)
        blob += rs[0][3]["data"]
        fallback += 1
    eof = eof or len(blob) == size

    got = cap.step("%s. FTP CalcFileCRC32 %r" % (label, path),
                   [ftp_frame(next(FTP_SEQ), FTP_CALCFILECRC, len(path),
                              data=path)], 1.2)
    cacks = [r for r in only(got, "FILE_TRANSFER_PROTOCOL")
             if r[3]["opcode"] == FTP_ACK and r[3]["req_opcode"] == FTP_CALCFILECRC]
    crc = struct.unpack("<I", cacks[0][3]["data"][:4])[0] if cacks else None
    return {"size": size, "bytes": blob, "crc": crc,
            "data_frames": len(data_frames), "eof": eof, "session": session,
            "remaining": remaining, "offset_ok": offset_ok,
            "bad_delta": bad_delta, "fallback": fallback}


def main():
    fd = open_port()
    cap = Capture(fd)
    header("Bench capture - the #33-#36 conformance round (catalogue, Events, "
           "FTP, step-5 inertness)",
           "build/teensy40/zephyr/zephyr.hex, bomb row, built from d1aad4c "
           "2026-12-09 (the d60cdcf paced-CDC fix in the image: fault "
           "profile off, signing off, bench time scale 100 percent); a "
           "fresh flash and boot, so the store is full and the activation "
           "claims take the fresh path",
           "make teensy40 && teensy_loader_cli --mcu=imxrt1062 -v -w "
           "build/teensy40/zephyr/zephyr.hex",
           ROW, FNS, row="bomb")
    cap.drain(1.2)

    # -- 1. the probe: adopt the epoch (house step 1) ------------------------
    got = cap.step("1. probe: operation=NONE - refused UNSUPPORTED, still "
                   "names the current epoch", [req(PROBE, FN_DETONATE, 1)], 1.5)
    st = find_status(got, request_id=REQ_BASE + 1)
    epoch = st[0][2]["current_epoch"] if st else 0
    cap.check("probe refused UNSUPPORTED and named the epoch to adopt",
              bool(st) and st[0][2]["stage"] == "REJECTED"
              and st[0][2]["result"] == "UNSUPPORTED" and epoch > 0,
              "%s, curep=%d" % (st[0][1], epoch) if st else "no status")
    print("   adopted Instance epoch: %d" % epoch)

    # -- 2. the CEQ cadence on the change-driven reserve ----------------------
    got = cap.watch("2. watch 10 s of the idle stream: CURRENT_EVENT_SEQUENCE "
                    "every nominal 3 s, reset flag only on the boot frame",
                    10.0)
    seq_frames = ceqs(got)
    ceq_gaps = gaps([r[0] for r in seq_frames])
    print("   %d CURRENT_EVENT_SEQUENCE frame(s) in 10 s, host gaps %s s, "
          "median %.3f s" % (len(seq_frames), ceq_gaps, median(ceq_gaps)))
    for t, _k, text, f, _ln in seq_frames:
        print("     [%7.3f] %s" % (t, text))
    cap.check("CURRENT_EVENT_SEQUENCE broadcasts at the nominal 3 s interval",
              len(seq_frames) >= 3 and abs(median(ceq_gaps) - 3.0) <= 0.5,
              "median gap %.3f s over %d broadcast(s)"
              % (median(ceq_gaps), len(seq_frames)))
    flags = [f["flags"] for _t, _k, _x, f, _ln in seq_frames]
    cap.check("no observed CURRENT_EVENT_SEQUENCE carries the reset flag "
              "(the board booted long before attach; the flag rides the "
              "first broadcast after a manager init and no later one)",
              flags and all(fl == 0 for fl in flags),
              "flags seen: %s" % flags)
    ceq_now = max(f["sequence"] for _t, _k, _x, f, _ln in seq_frames) \
        if seq_frames else 0

    # -- 3. the store decides the shape of this run --------------------------
    got = cap.step("3. REQUEST_MESSAGE PAYLOAD_STATE: fresh store (ARM and "
                   "ACTIVATE, spending the unit) or post-activation (the "
                   "EVENT from the buffer, arm fn 2 to spend nothing)",
                   [request_message(NAMES["PAYLOAD_STATE"])], 1.5)
    states = only(got, "PAYLOAD_STATE")
    fn1 = [f for _t, _k, _x, f, _ln in states if f["function_id"] == FN_DETONATE]
    post = bool(fn1) and fn1[0]["act"] == "COMPLETED"
    for _t, _k, text, _f, _ln in states:
        print("     %s" % text)
    print("   store: %s" % ("post-activation (unit spent by runA on this "
                            "boot)" if post else "fresh (spending it now)"))

    # -- 4. the served catalogue's boot surface ------------------------------
    got = cap.step("4. REQUEST_MESSAGE PAYLOAD_CATALOGUE_STATUS: the served "
                   "document reports AVAILABLE, revision 1, file CRC",
                   [request_message(NAMES["PAYLOAD_CATALOGUE_STATUS"])], 1.5)
    cs = only(got, "PAYLOAD_CATALOGUE_STATUS")
    cap.check("PAYLOAD_CATALOGUE_STATUS state=AVAILABLE, catalogue_revision=1",
              bool(cs) and cs[0][3]["state"] == "AVAILABLE"
              and cs[0][3]["catalogue_revision"] == 1,
              cs[0][2] if cs else "no status")
    cat_crc = cs[0][3]["catalogue_file_crc"] if cs else 0
    cap.check("catalogue_file_crc is nonzero (the CRC32 of the served bytes)",
              cat_crc != 0, "catalogue_file_crc=%08x" % cat_crc)

    # -- 5. per-Instance descriptor_revision on PAYLOAD_INFO -----------------
    got = cap.step("5. REQUEST_MESSAGE PAYLOAD_INFO: every Function reports "
                   "the descriptor revision #36 made per-epoch",
                   [request_message(NAMES["PAYLOAD_INFO"])], 1.5)
    infos = only(got, "PAYLOAD_INFO")
    drevs = {f["descriptor_revision"] for _t, _k, _x, f, _ln in infos}
    print("   %d PAYLOAD_INFO frame(s): %s"
          % (len(infos), [(f["function_id"], f["descriptor_revision"],
                           f["instance_epoch"])
                          for _t, _k, _x, f, _ln in infos]))
    cap.check("PAYLOAD_INFO descriptor_revision is 1 - the value eacaadb "
              "starts each Instance epoch at (nonzero, per-epoch state)",
              len(infos) == len(FNS) and drevs == {1},
              "revisions %s on %d Function(s)" % (sorted(drevs), len(infos)))

    # -- 6. the Activation and its bound EVENT -------------------------------
    ev_seq, ev_payload = 0, None
    if post:
        got = cap.step("6. REQUEST_EVENT at the CURRENT_EVENT_SEQUENCE number "
                       "%d: the activation_completed EVENT runA watched "
                       "issued on this boot, returned from the buffer"
                       % ceq_now,
                       [request_event(ceq_now, ceq_now)], 1.5)
        re = [r for r in only(got, "EVENT") if r[3]["sequence"] == ceq_now]
        if re:
            _t, _k, text, f, _ln = re[0]
            ev_seq = f["sequence"]
            ev_payload = (f["wire_id"], f["event_time_boot_ms"], f["args"],
                          f["log_levels"])
            print("   buffered event: %s" % text)
        cap.check("the buffered EVENT is activation_completed with the "
                  "composed id (component_id<<24)|eventId = %d, at the very "
                  "sequence the broadcast names (%d)" % (WIRE_ID, ceq_now),
                  bool(re) and re[0][3]["wire_id"] == WIRE_ID
                  and re[0][3]["sequence"] == ceq_now,
                  re[0][2] if re else "no EVENT at that sequence")
        if re:
            want_args = struct.pack("<HHQ", PAYLOAD, FN_DETONATE, epoch)
            cap.check("its arguments are the 12 identity bytes little-endian "
                      "(payload_id=%d, function_id=%d, instance_epoch=%d) and "
                      "log_levels is INFO, broadcast destination"
                      % (PAYLOAD, FN_DETONATE, epoch),
                      re[0][3]["args"][:12] == want_args
                      and re[0][3]["log_levels"] == 0x66
                      and re[0][3]["dest"] == (0, 0),
                      "args[:12]=%s logs=%02x dest=%s"
                      % (re[0][3]["args"][:12].hex(), re[0][3]["log_levels"],
                         re[0][3]["dest"]))
    else:
        mark = len(cap.master)
        got = cap.step("6. ARM command-detonate - step 5 stays permissive "
                       "while no system-manager CONTROL_STATUS has been "
                       "received",
                       [req(ARM, FN_DETONATE, 2, epoch=epoch)], 1.5)
        st = find_status(got, request_id=REQ_BASE + 2)
        cap.check("ARM accepted COMPLETED/SUCCESS with no CONTROL_STATUS on "
                  "the link (no NOT_IN_CONTROL anywhere on this boot)",
                  bool(st) and st[0][2]["stage"] == "COMPLETED"
                  and st[0][2]["result"] == "SUCCESS",
                  st[0][1] if st else "no status")
        got = cap.step("6b. ACTIVATE command-detonate: the run completes and "
                       "the bound activation_completed EVENT rides the "
                       "change-driven reserve",
                       [req(ACTIVATE, FN_DETONATE, 3, epoch=epoch)], 2.5)
        mine = find_status(cap.master[mark:], request_id=REQ_BASE + 3)
        stages = [m[2]["stage"] for m in mine]
        print("   every stage this key got: %s" % stages)
        cap.check("ACTIVATE completed: EXECUTING then COMPLETED/SUCCESS "
                  "under its key",
                  "COMPLETED" in stages
                  and mine[-1][2]["result"] == "SUCCESS",
                  "stages: %s final result: %s"
                  % (stages, mine[-1][2]["result"] if mine else "-"))
        evs = [r for r in only(cap.master[mark:], "EVENT")
               if r[3]["wire_id"] == WIRE_ID]
        cap.check("the activation_completed EVENT is on the wire with the "
                  "composed id (component_id<<24)|eventId = %d" % WIRE_ID,
                  len(evs) == 1, "%d EVENT frame(s) with that id" % len(evs))
        if evs:
            _t, _k, text, f, _ln = evs[0]
            before = [r for r in ceqs(cap.master) if r[0] < _t]
            last_seq = before[-1][3]["sequence"] if before else 0
            print("   event: %s (expected log_levels 0x66, dest (0,0))" % text)
            cap.check("its sequence continues CURRENT_EVENT_SEQUENCE "
                      "(%d -> %d)" % (last_seq, f["sequence"]),
                      f["sequence"] == last_seq + 1,
                      "last CURRENT_EVENT_SEQUENCE %d, EVENT sequence %d"
                      % (last_seq, f["sequence"]))
            want_args = struct.pack("<HHQ", PAYLOAD, FN_DETONATE, epoch)
            cap.check("its arguments are the 12 identity bytes little-endian "
                      "(payload_id=%d, function_id=%d, instance_epoch=%d) "
                      "and log_levels is INFO, broadcast destination"
                      % (PAYLOAD, FN_DETONATE, epoch),
                      f["args"][:12] == want_args
                      and f["log_levels"] == 0x66 and f["dest"] == (0, 0),
                      "args[:12]=%s logs=%02x dest=%s"
                      % (f["args"][:12].hex(), f["log_levels"], f["dest"]))
            ev_seq = f["sequence"]
            ev_payload = (f["wire_id"], f["event_time_boot_ms"], f["args"],
                          f["log_levels"])

    # -- 7. the same key pulled twice answers identically --------------------
    if ev_seq:
        got = cap.step("7. REQUEST_EVENT at %d twice more in one command: the "
                       "buffer answers every pull with the same frame"
                       % ev_seq,
                       [request_event(ev_seq, ev_seq),
                        request_event(ev_seq, ev_seq)], 1.5)
        re = [r for r in only(got, "EVENT") if r[3]["sequence"] == ev_seq]
        same = len(re) >= 1 and all(
            (r["wire_id"], r["event_time_boot_ms"], r["args"],
             r["log_levels"]) == ev_payload for _t, _k, _x, r, _ln in re)
        cap.check("the buffered EVENT is returned verbatim (%d identical "
                  "frame(s) on repeat pulls)" % len(re),
                  len(re) >= 1 and same,
                  "%d EVENT frame(s)" % len(re))

    # -- 8. step-5 inertness on the live gate --------------------------------
    if post:
        got = cap.step("8. ARM proximity (fn 2) - spends no unit and proves "
                       "step 5 is still permissive: this host has sent no "
                       "CONTROL_STATUS (512) on this boot",
                       [req(ARM, FN_PROXIMITY, 4, epoch=epoch)], 1.5)
        st = find_status(got, request_id=REQ_BASE + 4)
        cap.check("ARM of a second Function answers COMPLETED/SUCCESS with "
                  "no CONTROL_STATUS ever received (no NOT_IN_CONTROL on "
                  "this boot; runA's fn-1 ARM and ACTIVATE were accepted the "
                  "same way)",
                  bool(st) and st[0][2]["stage"] == "COMPLETED"
                  and st[0][2]["result"] == "SUCCESS",
                  st[0][1] if st else "no status")

    # -- 9. REQUEST_EVENT on a long-lost sequence ----------------------------
    got = cap.step("9. REQUEST_EVENT at sequence 0, which the eight-deep "
                   "buffer holds no more: reason UNAVAILABLE naming the "
                   "oldest sequence still held", [request_event(0, 0)], 1.5)
    err = only(got, "RESPONSE_EVENT_ERROR")
    cap.check("REQUEST_EVENT(0,0) answers RESPONSE_EVENT_ERROR with reason "
              "UNAVAILABLE and sequence_oldest_available=%d, addressed to "
              "the requester" % max(ev_seq, 1),
              len(err) == 1 and err[0][3]["requested_sequence"] == 0
              and err[0][3]["reason"] == 0
              and err[0][3]["oldest_available"] == max(ev_seq, 1)
              and err[0][3]["target"] == (CLIENT_SYS, CLIENT_COMP),
              err[0][2] if err else "no answer")

    # -- 10. FTP: the catalogue document end to end --------------------------
    ftp_seen_before = len(only(cap.master, "FILE_TRANSFER_PROTOCOL"))
    cat = ftp_fetch(cap, CAT_PATH, "10")
    if cat:
        burst_ok = cat["eof"] and cat["fallback"] == 0
        link_cut = (not burst_ok) and cat["bad_delta"] > 0
        cap.check("BurstReadFile of %s: ACK names the remaining %d byte(s); "
                  "%s" % (CAT_PATH.decode(), cat["size"],
                          "the burst delivered the whole document"
                          if burst_ok else
                          "the bench CDC link cut the burst after %d of %d "
                          "data frame(s) (%d bad bytes lost mid-frame) and "
                          "ReadFile finished it"
                          % (cat["data_frames"],
                             (cat["size"] + FTP_DATA_MAX - 1) // FTP_DATA_MAX,
                             cat["bad_delta"])),
                  (burst_ok or link_cut) and cat["remaining"] == cat["size"],
                  "ack remaining=%s, %d of %d byte(s), document_eof=%s, "
                  "ReadFile finished %d frame(s), %d bad bytes"
                  % (cat["remaining"], len(cat["bytes"]), cat["size"],
                     cat["eof"], cat["fallback"], cat["bad_delta"]))
        cap.check("every data frame's offset continues where the last one "
                  "stopped (no gap, no overlap)", cat["offset_ok"],
                  "%d burst + %d ReadFile frame(s)"
                  % (cat["data_frames"], cat["fallback"]))
        cap.check("the complete document was received: bytes == the size "
                  "OpenFileRO named (ICD: 966 bytes as served)",
                  len(cat["bytes"]) == cat["size"] == 966,
                  "%d of %d byte(s)" % (len(cat["bytes"]), cat["size"]))
        try:
            doc = json.loads(cat["bytes"].decode())
            parsed = isinstance(doc, dict)
        except ValueError as e:
            parsed = False
            print("   JSON parse failed: %s" % e)
        cap.check("the reassembled bytes parse as JSON", parsed,
                  "%d byte(s)" % len(cat["bytes"]))
        cap.check("the document's CRC32 == the CalcFileCRC32 answer == "
                  "catalogue_file_crc in the status frame",
                  cat["crc"] == mavlink_crc32(cat["bytes"]) == cat_crc != 0,
                  "local %08x, CalcFileCRC32 %08x, status %08x"
                  % (mavlink_crc32(cat["bytes"]), cat["crc"], cat_crc))
        if burst_ok:
            cap.check("the burst frame count is the chunk arithmetic (%d "
                      "bytes at chunk %d)" % (cat["size"], FTP_DATA_MAX),
                      cat["data_frames"] ==
                      (cat["size"] + FTP_DATA_MAX - 1) // FTP_DATA_MAX,
                      "%d data frame(s)" % cat["data_frames"])
        got = cap.step("10t. FTP TerminateSession, then 2 s of silence",
                       [ftp_frame(next(FTP_SEQ), FTP_TERMINATESESSION, 0,
                                  session=cat["session"])], 1.0)
        tacks = [r for r in only(got, "FILE_TRANSFER_PROTOCOL")
                 if r[3]["opcode"] == FTP_ACK]
        cap.check("TerminateSession answered with ACK", bool(tacks),
                  tacks[0][2] if tacks else "no ack")
        w = cap.watch("10w. no fetch running: no unsolicited FTP frames", 2.0)
        cap.check("no unsolicited FILE_TRANSFER_PROTOCOL frame while idle "
                  "(and none at all before the first fetch: %d)"
                  % ftp_seen_before,
                  len(only(w, "FILE_TRANSFER_PROTOCOL")) == 0
                  and ftp_seen_before == 0,
                  "%d FTP frame(s) in the idle 2 s, %d before any fetch"
                  % (len(only(w, "FILE_TRANSFER_PROTOCOL")), ftp_seen_before))

    # -- 11. FTP: the general and events documents ---------------------------
    meta = ftp_fetch(cap, META_PATH, "11")
    if meta:
        ok_json = False
        types = []
        try:
            doc = json.loads(meta["bytes"].decode())
            ok_json = True
            types = [(e["type"], e["uri"]) for e in doc["metadataTypes"]]
        except (ValueError, KeyError):
            pass
        print("   metadataTypes listed: %s" % types)
        cap.check("/COMPONENT.metadata: burst completes, parses as JSON, and "
                  "lists %s under COMP_METADATA_TYPE_EVENTS (4) beside the "
                  "catalogue" % EVENTS_PATH.decode(),
                  meta["eof"] and len(meta["bytes"]) == meta["size"] > 0
                  and ok_json and (4, "mftp:///EVENTS.metadata") in types
                  and any(t == 53000 for t, _u in types),
                  "%d byte(s), types %s" % (len(meta["bytes"]), types))
        cap.step("11t. FTP TerminateSession",
                 [ftp_frame(next(FTP_SEQ), FTP_TERMINATESESSION, 0,
                            session=meta["session"])], 1.0)
    evd = ftp_fetch(cap, EVENTS_PATH, "12")
    if evd:
        ok_json = False
        ids = []
        try:
            doc = json.loads(evd["bytes"].decode())
            ok_json = True
            ids = sorted(d.get("id") for d in doc.get("events", []))
        except (ValueError, KeyError, TypeError):
            pass
        print("   events document defines ids: %s" % ids)
        cap.check("/EVENTS.metadata: burst completes, parses as JSON, and "
                  "defines the bound events under their composed ids "
                  "(%d, %d, %d)" % (WIRE_ID, WIRE_ID_RAISED, WIRE_ID_CLEARED),
                  evd["eof"] and len(evd["bytes"]) == evd["size"] > 0
                  and ok_json
                  and all(i in ids for i in (WIRE_ID, WIRE_ID_RAISED,
                                             WIRE_ID_CLEARED)),
                  "%d byte(s), ids %s" % (len(evd["bytes"]), ids))
        cap.step("12t. FTP TerminateSession",
                 [ftp_frame(next(FTP_SEQ), FTP_TERMINATESESSION, 0,
                            session=evd["session"])], 1.0)
        w = cap.watch("12w. fetches done: 2 s with no FTP on the wire", 2.0)
        cap.check("no FILE_TRANSFER_PROTOCOL frame after the last Terminate",
                  len(only(w, "FILE_TRANSFER_PROTOCOL")) == 0,
                  "%d FTP frame(s)" % len(only(w, "FILE_TRANSFER_PROTOCOL")))

    finish(cap)
    sys.stdout.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
