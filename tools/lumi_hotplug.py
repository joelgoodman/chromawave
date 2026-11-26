#!/usr/bin/env python3
"""Capture what a device announces when it is physically reconnected.

Waits for the port to disappear, waits for it to reappear, then opens it and
records every byte for N seconds with host timestamps. Enumeration bursts are
short, so the port is opened within ~100 ms of becoming visible.

  lumi_hotplug.py --out captures/009_coldplug.jsonl --port LUMI --seconds 20
"""
from __future__ import annotations

import argparse
import json
import time

import rtmidi


def ports():
    return rtmidi.MidiIn().get_ports()


def find(pat):
    for i, n in enumerate(ports()):
        if pat.lower() in n.lower():
            return i, n
    return None, None


def wait_for(pat, present, timeout, what):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        i, n = find(pat)
        if (i is not None) == present:
            print(f"# {what} after {time.monotonic() - t0:.1f}s", flush=True)
            return i, n
        time.sleep(0.1)
    raise SystemExit(f"timed out waiting for {what}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--port", default="LUMI")
    ap.add_argument("--seconds", type=float, default=20.0)
    ap.add_argument("--unplug-timeout", type=float, default=30.0)
    ap.add_argument("--replug-timeout", type=float, default=60.0)
    args = ap.parse_args()

    wait_for(args.port, False, args.unplug_timeout, "unplugged")
    index, name = wait_for(args.port, True, args.replug_timeout, "reappeared")

    mi = rtmidi.MidiIn()
    mi.open_port(index)
    mi.ignore_types(sysex=False, timing=True, active_sense=True)

    out = open(args.out, "w", buffering=1)
    out.write(json.dumps({"kind": "header", "label": "coldplug", "port": name,
                          "wall_clock": time.time()}) + "\n")
    t0 = time.perf_counter()
    count = 0

    def cb(event, _d=None):
        nonlocal count
        msg, delta = event
        out.write(json.dumps({"t_host": time.perf_counter() - t0,
                              "t_delta": delta, "bytes": list(msg),
                              "n": count}) + "\n")
        count += 1

    mi.set_callback(cb)
    print(f"# recording {name!r} for {args.seconds}s -> {args.out}", flush=True)
    while time.perf_counter() - t0 < args.seconds:
        time.sleep(0.05)
    out.write(json.dumps({"kind": "trailer", "events": count}) + "\n")
    out.close()
    print(f"# {count} events", flush=True)


if __name__ == "__main__":
    raise SystemExit(main())
