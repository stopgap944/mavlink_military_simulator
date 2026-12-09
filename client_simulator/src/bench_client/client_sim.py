#!/usr/bin/env python3
"""Bench Client simulator entry point.

Point it at a connection and it greets the device, runs the dialect's
discovery sequence, and drives the Bench link from there. The connection
is a serial node or a network endpoint (see transport.py for the forms);
named or not, a bare tool still auto-discovers the Bench link node. The
session seam lives in session.py, the modes in modes.py; this file only
turns arguments into a link and a run.

Usage:
    client_sim.py                # the unattended startup chain - the name the
                                 # evidence was written against, so no mode
                                 # flag means startup
    client_sim.py --startup      # the same run, named
    client_sim.py --script FILE  # scripted mode: a key sequence with inline
                                 # expectations, drawn if the output is a
                                 # terminal and the exit report alone if not
    client_sim.py --interactive  # interactive mode: hold the Bench link open,
                                 # draw the interface, drive one thing per key
    client_sim.py --check        # offline self-check, no board attached
    client_sim.py tcp:192.168.1.10:5760 --interactive
                                 # a foreign implementation over the network
"""
import argparse
import sys

from bench_client import modes
from bench_client import operations as ops
from bench_client import selfcheck
from bench_client import session
from bench_client import transport


def build_parser():
    parser = argparse.ArgumentParser(
        prog="bench-client",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description="MAVLink-M Bench Client simulator. Run it as "
                    "`python -m bench_client` from client_simulator, or "
                    "the bench-client script.",
        epilog="connection forms:\n"
               "  serial:///dev/cu.usbmodem2101:115200"
               "   serial node and its baud\n"
               "  /dev/cu.usbmodem2101[:115200]          "
               "the same, unschemed\n"
               "  udp:14550                              "
               "answer whichever peer speaks\n"
               "  udpout:192.168.1.10:14551              "
               "speak to one fixed peer\n"
               "  tcp:192.168.1.10:5760                  "
               "connect out to a peer\n"
               "  tcpin:5770                             "
               "wait for a peer to connect\n"
               "  udp6:fe80::1%en0:14550                 "
               "UDP over IPv6, %scope optional\n"
               "  tcp6:fe80::1%en0:5760                  "
               "TCP over IPv6, %scope optional\n")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--startup", action="store_true",
                      help="run the startup chain unattended and assert what "
                           "it saw (the default, so a bare invocation still "
                           "runs it)")
    mode.add_argument("--script", default=None, metavar="FILE",
                      help="replay a key script with inline expectations: "
                           "one step per line, each reading like the flow it "
                           "drives")
    mode.add_argument("--interactive", action="store_true",
                      help="draw the interface and drive one thing per key "
                           "press until q")
    mode.add_argument("--check", action="store_true",
                      help="offline self-check: encode, decode, the discovery "
                           "ladder, the key map, the clock math and the "
                           "record format, with no Bench link attached")
    parser.add_argument("connection", nargs="?", default=None,
                        help="connection string: a serial node "
                             "(or serial:///dev/...:115200), or a network "
                             "endpoint - udp:, udpout:, tcp:, tcpin:, "
                             "udp6:, tcp6: (see the forms below; "
                             "default: auto-discovered serial node)")
    parser.add_argument("--port", default=None,
                        help="Bench link node (default: globbed from "
                             "/dev/cu.usbmodem*)")
    parser.add_argument("--baud", type=int, default=transport.DEFAULT_BAUD)
    parser.add_argument("--sys", type=int, default=session.DEFAULT_SYS_ID,
                        help="system id for every frame this Client sends")
    parser.add_argument("--comp", type=int,
                        default=session.DEFAULT_COMP_ID,
                        help="component id; override it so two simulators "
                             "can coexist on one link")
    parser.add_argument("--run-dir", default=None,
                        help="run artifact directory (default: stamped at "
                             "start under the repository's "
                             "docs/evidence/client-sim)")
    return parser


def main(argv=None, out=None, is_terminal=None, link=None, keys=None,
         opener=None, session_id=None):
    """Run one mode and hand back its exit status.

    link, keys and opener are how a test keeps the Bench link and the keyboard
    out of the run: pass a link and the entry point never resolves a port, and
    pass keys and the interactive mode never reads the terminal.
    """
    args = build_parser().parse_args(argv)
    out = out or sys.stdout
    if is_terminal is None:
        is_terminal = hasattr(out, "isatty") and out.isatty()

    if args.check:
        return 1 if selfcheck.run(out, run_dir=args.run_dir) else 0

    if args.sys == 0 or args.comp == 0:
        # The interface control document, step 3: a requester key carrying a 0
        # gets no status at all, so the run would watch its own operations go
        # unanswered and read that as a dead device.
        out.write("a requester key of 0 is answered with silence, not with a "
                  "refusal: system id %d, component id %d - name this Client "
                  "so the answers can be matched to it\n"
                  % (args.sys, args.comp))
        return 1

    if link is None:
        try:
            # A real Bench link runs the spec's two threads: this reader
            # thread takes frames off it, and the run's thread owns every
            # send behind the wrapper's lock.
            link = transport.ThreadedReaderLink(
                transport.open_connection(args.connection or args.port,
                                          args.baud, opener))
        except (transport.LinkNotFound, transport.LinkBusy) as exc:
            out.write("%s\n" % exc)
            return 1

    common = dict(run_dir=args.run_dir, sys_id=args.sys, comp_id=args.comp,
                  session_id=session_id or ops.new_session_id())
    try:
        if args.script is not None:
            return _scripted(args, link, out, is_terminal, common)
        if args.interactive:
            result = modes.interactive(link, out, keys=keys, **common)
        else:
            result = modes.startup(link, out, **common)
    finally:
        link.close()
    return result.exit_status


def _scripted(args, link, out, is_terminal, common):
    try:
        with open(args.script) as handle:
            text = handle.read()
    except OSError as exc:
        out.write("cannot read key script %s: %s\n" % (args.script, exc))
        return 1
    return modes.scripted(link, text, out, is_terminal, **common).exit_status


if __name__ == "__main__":
    sys.exit(main())
