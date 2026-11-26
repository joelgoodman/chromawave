#!/usr/bin/env python3
"""Send a ROLI BLOCKS-protocol packet to the LUMI and optionally record replies.

Packet layout (from WeAreROLI/roli_blocks_basics, ISC licence):

  F0 00 21 10 77 <deviceIndex>   header, 6 bytes
  <28-bit timestamp>             we send zero
  <7-bit message type>           MessageFromHost: deviceCommand = 0x01
  <9-bit command>                DeviceCommands: beginAPIMode 0x00, endAPIMode 0x02,
                                 requestTopologyMessage 0x01, ping 0x03
  <check>                        c = len(payload); c = 3c + b per byte; & 0x7F
  F7

Payload after the header is written into 7-bit bytes LSB-first, so a command with a
zero timestamp occupies bytes [00 00 00 00 <type> <hi> <lo>].

  lumi_send.py --command ping
  lumi_send.py --command begin-APIMode --record 6
"""
from __future__ import annotations

import argparse
import json
import time

import rtmidi

COMMANDS = {
    "requestTopology": 0x01,
    "endAPIMode": 0x02,
    "ping": 0x03,
    "beginAPIMode": 0x00,
}


def checksum(payload: bytes) -> int:
    c = len(payload) & 0xFF
    for b in payload:
        c = (c + (c * 2 + b)) & 0xFF
    return c & 0x7F


def packet(command: int, device_index: int = 0x7D) -> bytes:
    # Payload starts immediately after the 6-byte header (no timestamp field;
    # earlier probes wrongly inserted 28 zero bits, which invalidated them).
    bits = 0
    nbits = 0
    fields = [(0x01, 7), (command, 9)]
    for value, width in fields:
        bits |= (value & ((1 << width) - 1)) << nbits
        nbits += width
    payload = bytearray()
    v = bits
    remaining = nbits
    while remaining > 0:
        take = min(7, remaining)
        payload.append(v & 0x7F)
        v >>= 7
        remaining -= take
    body = bytes(payload)
    return (bytes([0xF0, 0x00, 0x21, 0x10, 0x77, device_index]) + body
            + bytes([checksum(body), 0xF7]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--command", required=True, choices=sorted(COMMANDS))
    ap.add_argument("--index", type=lambda s: int(s, 0), default=0x7D)
    ap.add_argument("--port", default="LUMI")
    ap.add_argument("--record", type=float, default=0.0,
                    help="seconds to record replies (0 = none)")
    ap.add_argument("--out", default="captures/reply.jsonl")
    args = ap.parse_args()

    pkt = packet(COMMANDS[args.command], args.index)
    print("tx:", " ".join(f"{b:02X}" for b in pkt), flush=True)

    out = rtmidi.MidiOut()
    dst = next(i for i, n in enumerate(out.get_ports()) if args.port.lower() in n.lower())
    out.open_port(dst)
    out.send_message(list(pkt))
    time.sleep(0.05)
    out.close_port()

    if args.record <= 0:
        return

    mi = rtmidi.MidiIn()
    src = next(i for i, n in enumerate(mi.get_ports()) if args.port.lower() in n.lower())
    mi.open_port(src)
    mi.ignore_types(sysex=False, timing=True, active_sense=True)
    fh = open(args.out, "w", buffering=1)
    fh.write(json.dumps({"kind": "header", "wall_clock": time.time(), "tx": list(pkt)}) + "\n")
    t0 = time.perf_counter()
    count = 0

    def cb(event, _d=None):
        nonlocal count
        msg, delta = event
        fh.write(json.dumps({"t_host": time.perf_counter() - t0,
                             "t_delta": delta, "bytes": list(msg), "n": count}) + "\n")
        print(f"rx {time.perf_counter() - t0:6.3f}", " ".join(f"{b:02X}" for b in msg[:20]))
        count += 1

    mi.set_callback(cb)
    while time.perf_counter() - t0 < args.record:
        time.sleep(0.02)
    fh.close()
    print(f"# {count} replies in {args.record}s -> {args.out}", flush=True)


if __name__ == "__main__":
    main()
