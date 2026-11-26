#!/usr/bin/env python3
"""Decode/encode the ROLI Hardware Driver ('roli-hub') TCP protocol.

Framing:   4-byte magic 2C 9E B4 F2, u32 little-endian payload length, payload.

Payload grammar (reverse-engineered from captures, validated by exact frame
consumption):

    node  := name NUL  a  b
             if a == 0:  b children, each prefixed by 0x01 and parsed as a node
             if a == 1:  b fields, each:  name NUL 0x01 L T <L-1 bytes>

    types:  0x01 int32 (4B LE)   0x02 false    0x03 true
            0x04 float64 (8B LE) 0x05 stringNUL 0x06 int64 (8B LE)

This is not documented by ROLI; it is inferred. `decode` refuses to print a tree
unless the parse consumes the payload exactly, so a bad inference fails loudly.

  blocks_server.py decode captures/hub_12910_raw.bin
  blocks_server.py request-block --uid 13008390972498848437 --listen 4
"""
from __future__ import annotations

import argparse
import socket
import struct
import sys

MAGIC = b"\x2c\x9e\xb4\xf2"


class Reader:
    def __init__(self, buf):
        self.b = buf
        self.i = 0

    def u8(self):
        v = self.b[self.i]
        self.i += 1
        return v

    def take(self, n):
        v = self.b[self.i:self.i + n]
        self.i += n
        return v

    def name(self):
        j = self.b.index(0, self.i)
        s = self.b[self.i:j]
        self.i = j + 1
        return s.decode("utf-8", "replace")


def parse_value(r):
    l, t = r.u8(), r.u8()
    payload = r.take(l - 1)
    if t == 0x01:
        return struct.unpack("<i", payload)[0]
    if t == 0x02:
        return False
    if t == 0x03:
        return True
    if t == 0x04:
        return struct.unpack("<d", payload)[0]
    if t == 0x06:
        return struct.unpack("<Q", payload)[0]
    if t == 0x05:
        return payload[:-1].decode("utf-8", "replace")
    return ("<type 0x%02x>" % t, payload)


def parse_node(r):
    name = r.name()
    a, b = r.u8(), r.u8()
    if a == 0:
        children = []
        for _ in range(b):
            assert r.u8() == 0x01, "expected child marker"
            children.append(parse_node(r))
        return name, children
    if a == 1:
        fields = {}
        for _ in range(b):
            key = r.name()
            assert r.u8() == 0x01, "expected field marker"
            fields[key] = parse_value(r)
        return name, fields
    raise ValueError(f"unknown node kind {a} for {name!r}")


def frames(buf):
    i = 0
    while i + 8 <= len(buf):
        if buf[i:i + 4] != MAGIC:
            i += 1
            continue
        n = struct.unpack("<I", buf[i + 4:i + 8])[0]
        yield buf[i + 8:i + 8 + n]
        i += 8 + n


def decode(buf):
    out = []
    for p in frames(buf):
        r = Reader(p)
        node = parse_node(r)
        rest = p[r.i:]
        if rest and any(rest):
            raise ValueError(f"parse stopped at {r.i}/{len(p)} in {node[0]}: "
                             f"residual {rest[:16]!r}")
        out.append(node)
    return out


# --- encoding ---------------------------------------------------------------

def enc_value(t, v):
    if t == 0x05:
        body = v.encode() + b"\x00"
    elif t == 0x06:
        body = struct.pack("<Q", v)
    elif t == 0x01:
        body = struct.pack("<i", v)
    elif t == 0x04:
        body = struct.pack("<d", v)
    else:
        body = b""
    return bytes([0x01, len(body) + 1, t]) + body


def enc_node(name, fields=None, children=None):
    head = name.encode() + b"\x00"
    if children is not None:
        out = head + bytes([0x00, len(children)])
        for c in children:
            out += b"\x01" + enc_node(*c)
        return out
    fields = fields or {}
    out = head + bytes([0x01, len(fields)])
    for k, (t, v) in fields.items():
        out += k.encode() + b"\x00" + enc_value(t, v)
    return out


def frame(payload):
    return MAGIC + struct.pack("<I", len(payload)) + payload


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)

    d = sub.add_parser("decode")
    d.add_argument("file")

    rb = sub.add_parser("request-block")
    rb.add_argument("--uid", type=int, required=True)
    rb.add_argument("--port", type=int, default=12910)
    rb.add_argument("--listen", type=float, default=4.0)

    args = ap.parse_args()
    if args.cmd == "decode":
        for name, body in decode(open(args.file, "rb").read()):
            print(name)
            if isinstance(body, dict):
                for k, v in body.items():
                    print(f"    {k} = {v!r}")
            else:
                for child in body:
                    print(f"  child: {child[0]}")
                    if isinstance(child[1], dict):
                        for k, v in child[1].items():
                            print(f"    {k} = {v!r}")
        return

    payload = enc_node("RequestBlock", {"uid": (0x06, args.uid)})
    s = socket.create_connection(("127.0.0.1", args.port), timeout=2)
    s.sendall(frame(payload))
    print(f"sent {len(payload)}B: {payload!r}")
    s.settimeout(args.listen)
    buf = b""
    try:
        while True:
            chunk = s.recv(4096)
            if not chunk:
                break
            buf += chunk
    except socket.timeout:
        pass
    open("captures/hub_arm_response.bin", "wb").write(buf)
    print(f"received {len(buf)}B -> captures/hub_arm_response.bin")
    for name, body in decode(buf):
        print(" ", name, body)


if __name__ == "__main__":
    main()
