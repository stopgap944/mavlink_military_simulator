#!/usr/bin/env python3
"""Bench Client simulator entry point.

Point it at a connection and it greets the device, runs the dialect's
discovery sequence, and prints the Payloads and Functions the device
advertises under their Display labels. The session seam lives in session.py;
this file only turns arguments into a link and a run.
"""
import argparse
import sys

import session
import transport


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="MAVLink-M Bench Client simulator.")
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
                             "start under docs/evidence/client-sim)")
    parser.add_argument("--script", default=None,
                        help="key script file, one key press per line")
    args = parser.parse_args(argv)

    try:
        port = args.port or transport.discover_port()
        link = transport.open_port(port, args.baud)
    except (transport.LinkNotFound, transport.LinkBusy) as exc:
        print(exc)
        return 1

    keys = ()
    if args.script:
        with open(args.script) as fh:
            keys = [line.strip() for line in fh if line.strip()]
    try:
        result = session.run(link=link, keys=keys, out=sys.stdout,
                             run_dir=args.run_dir, sys_id=args.sys,
                             comp_id=args.comp)
    finally:
        link.close()
    return result.exit_status


if __name__ == "__main__":
    sys.exit(main())
