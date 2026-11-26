#!/usr/bin/env python3
"""Timestamped CoreMIDI capture for ROLI LUMI / BLOCKS (and any other controller).

Writes JSON Lines, one event per line, preserving the RAW bytes and two clocks:
  t_host   time.perf_counter() at the moment our callback ran (microseconds)
  t_delta  the driver's own delta time reported by CoreMIDI/rtmidi

Nothing is normalised, quantised or merged. SysEx is kept in full. This is the
primary evidence format for the protocol spec: captures must be replayable
byte-for-byte.

Usage:
  lumi_capture.py --list
  lumi_capture.py --out captures/idle.jsonl --seconds 10
  lumi_capture.py --out captures/note_c4.jsonl --seconds 20 --label note_c4
"""
from __future__ import annotations

import argparse
import json
import sys
import time

import rtmidi


def list_ports() -> int:
    mi = rtmidi.MidiIn()
    mo = rtmidi.MidiOut()
    print("inputs:")
    for i, name in enumerate(mi.get_ports()):
        print(f"  [{i}] {name}")
    print("outputs:")
    for i, name in enumerate(mo.get_ports()):
        print(f"  [{i}] {name}")
    return 0


def status_name(b0: int) -> str:
    return {
        0x80: "note_off", 0x90: "note_on", 0xA0: "poly_pressure",
        0xB0: "cc", 0xC0: "program", 0xD0: "channel_pressure",
        0xE0: "pitchbend", 0xF0: "system",
    }.get(b0 & 0xF0, "unknown")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--out")
    ap.add_argument("--seconds", type=float, default=10.0)
    ap.add_argument("--port", default="LUMI", help="substring of the input port name")
    ap.add_argument("--label", default="")
    ap.add_argument("--quiet", action="store_true", help="do not echo events to stdout")
    ap.add_argument("--keep-sensing", action="store_true",
                    help="keep active sensing / clock (dropped by default)")
    args = ap.parse_args()

    if args.list:
        return list_ports()
    if not args.out:
        ap.error("--out is required unless --list")

    mi = rtmidi.MidiIn()
    ports = mi.get_ports()
    matches = [i for i, n in enumerate(ports) if args.port.lower() in n.lower()]
    if not matches:
        print(f"no input port matching {args.port!r}; have {ports}", file=sys.stderr)
        return 2
    index = matches[0]
    port_name = ports[index]
    mi.open_port(index)
    # SysEx is essential (LED / control protocol). Sensing and clock are noise
    # for gesture captures but must be kept when characterising timing.
    mi.ignore_types(sysex=False, timing=not args.keep_sensing,
                    active_sense=not args.keep_sensing)

    t0 = time.perf_counter()
    wall0 = time.time()
    count = 0
    out = open(args.out, "w", buffering=1)
    out.write(json.dumps({
        "kind": "header", "label": args.label, "port": port_name,
        "wall_clock": wall0, "perf_counter_zero": t0,
        "keep_sensing": args.keep_sensing,
    }) + "\n")

    def callback(event, _data=None):
        nonlocal count
        message, delta = event
        now = time.perf_counter()
        data = list(message)
        rec = {
            "t_host": now - t0,
            "t_delta": delta,
            "bytes": data,
            "n": count,
        }
        if data:
            rec["status"] = status_name(data[0])
            if data[0] < 0xF0:
                rec["channel"] = (data[0] & 0x0F) + 1
        out.write(json.dumps(rec) + "\n")
        count += 1
        if not args.quiet:
            hexs = " ".join(f"{b:02X}" for b in data[:24])
            more = " ..." if len(data) > 24 else ""
            print(f"{now - t0:9.6f}  {rec.get('status',''):17s} "
                  f"ch{rec.get('channel','-'):>2}  {hexs}{more}")

    mi.set_callback(callback)
    print(f"# capturing {port_name!r} for {args.seconds}s -> {args.out}", file=sys.stderr)
    print(f"# label={args.label!r}  start={time.strftime('%H:%M:%S')}", file=sys.stderr)
    try:
        while time.perf_counter() - t0 < args.seconds:
            time.sleep(0.05)
    except KeyboardInterrupt:
        pass
    mi.close_port()
    out.write(json.dumps({"kind": "trailer", "events": count,
                          "duration": time.perf_counter() - t0}) + "\n")
    out.close()
    print(f"# {count} events in {time.perf_counter() - t0:.2f}s", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
