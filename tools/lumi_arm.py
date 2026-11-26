#!/usr/bin/env python3
"""Arm the LUMI ourselves: send the driver's deviceControl keepalive pattern and
record whatever the device emits.

Frames are 11 bytes, payload starting at byte 6 (per re/REPORT.md):
  type 0x01, 9-bit command, then checksum.

  lumi_arm.py --seconds 12                 # send pattern, record, report events
  lumi_arm.py --seconds 12 --index 0x7D
  lumi_arm.py --seconds 12 --mode begin-only
"""
from __future__ import annotations

import argparse
import json
import sys
import time

import rtmidi

sys.path.insert(0, "tools")
from lumi_send import packet

HEARTBEAT = bytes([0xF0, 0, 0x21, 0x10, 0x77, 0x7D, 0, 0, 0, 0, 0x20, 0, 0, 0x6D, 0xF7])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=12)
    ap.add_argument("--index", type=lambda s: int(s, 0), default=0x7D)
    ap.add_argument("--mode", default="driver",
                    choices=["driver", "begin-only", "end-only", "ping-only"])
    ap.add_argument("--out", default="captures/arm_attempt.jsonl")
    args = ap.parse_args()

    out = rtmidi.MidiOut()
    oi = next(i for i, n in enumerate(out.get_ports()) if "LUMI" in n)
    out.open_port(oi)

    mi = rtmidi.MidiIn()
    ii = next(i for i, n in enumerate(mi.get_ports()) if "LUMI" in n)
    mi.open_port(ii)
    mi.ignore_types(sysex=False, timing=True, active_sense=True)

    fh = open(args.out, "w", buffering=1)
    fh.write(json.dumps({"kind": "header", "index": args.index, "mode": args.mode,
                         "wall_clock": time.time()}) + "\n")
    events = []

    def cb(ev, _d=None):
        msg, delta = ev
        fh.write(json.dumps({"t_host": time.perf_counter() - t0, "t_delta": delta,
                             "bytes": list(msg), "n": len(events)}) + "\n")
        events.append(bytes(msg))

    mi.set_callback(cb)
    t0 = time.perf_counter()

    # topology request once (driver uses broadcast index 0)
    out.send_message(list(packet(1, 0)))
    while True:
        el = time.perf_counter() - t0
        if el > args.seconds:
            break
        out.send_message(list(packet(3, args.index)))          # ping
        if args.mode == "driver":
            out.send_message(list(packet(0, args.index)))      # beginAPIMode
        elif args.mode == "end-only":
            out.send_message(list(packet(2, args.index)))      # endAPIMode
        time.sleep(0.2 if args.mode == "driver" else 0.4)

    time.sleep(0.3)
    fh.close()
    hb = sum(1 for e in events if e == HEARTBEAT)
    notes = sum(1 for e in events if len(e) == 3 and e[0] & 0xF0 in (0x80, 0x90))
    other = len(events) - hb - notes
    print(f"events={len(events)} heartbeat={hb} notes={notes} other={other} -> {args.out}",
          flush=True)
    for e in events:
        if len(e) == 3 and e[0] & 0xF0 in (0x80, 0x90):
            print("  note", e[0] & 0xF0 == 0x90, e[1], e[2], flush=True)
            break


if __name__ == "__main__":
    main()
