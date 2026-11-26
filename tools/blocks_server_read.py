#!/usr/bin/env python3
"""Read frames from the ROLI Hardware Driver ('roli-hub') TCP interface.

Observed framing on localhost:12911:  4-byte magic 2C 9E B4 F2, then a 32-bit
little-endian payload length, then an XML document. This tool only reads; it never
sends a command to the driver or the device.

  blocks_server_read.py --port 12911 --frames 1 --out captures/hub_12911.xml
"""
from __future__ import annotations

import argparse
import socket
import struct
import sys

MAGIC = b"\x2c\x9e\xb4\xf2"


def read_frame(sock):
    head = b""
    while len(head) < 8:
        chunk = sock.recv(8 - len(head))
        if not chunk:
            return None
        head += chunk
    magic, length = head[:4], struct.unpack("<I", head[4:8])[0]
    body = b""
    while len(body) < length:
        chunk = sock.recv(length - len(body))
        if not chunk:
            break
        body += chunk
    return magic, body


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=12911)
    ap.add_argument("--frames", type=int, default=1)
    ap.add_argument("--out")
    ap.add_argument("--timeout", type=float, default=3.0)
    args = ap.parse_args()

    s = socket.create_connection(("127.0.0.1", args.port), timeout=args.timeout)
    s.settimeout(args.timeout)
    out = open(args.out, "w") if args.out else sys.stdout
    for i in range(args.frames):
        frame = read_frame(s)
        if frame is None:
            print("# connection closed", file=sys.stderr)
            break
        magic, body = frame
        print(f"# frame {i}: magic={magic.hex()} len={len(body)}", file=sys.stderr)
        text = body.decode("utf-8", "replace")
        if args.out:
            out.write(text + "\n")
        else:
            print(text)
    out.close()
    s.close()


if __name__ == "__main__":
    main()
