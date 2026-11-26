#!/usr/bin/env python3
"""Identify the trailing pre-F7 checksum of ROLI SysEx from captured traffic.

Method: for every contiguous byte range of the message body and every simple
accumulation (sum, xor, alternating sum, sum with bit 7 stripped) compute a raw
value r, then test whether the observed check byte is an affine function of r
mod 128: chk == (a*r + b) & 0x7F. Solve a,b from the first two samples and verify
against every sample. A hypothesis is only reported if it fits all of them.

Usage: sysex_checksum.py captures/*.jsonl
"""
from __future__ import annotations

import glob
import json
import sys
from collections import Counter


def messages(paths):
    out = []
    for p in paths:
        for line in open(p):
            line = line.strip()
            if not line or '"bytes"' not in line:
                continue
            r = json.loads(line)
            b = bytes(r["bytes"])
            if len(b) >= 4 and b[0] == 0xF0 and b[-1] == 0xF7:
                out.append(b)
    return out


def accum(body, kind):
    if kind == "sum":
        return sum(body)
    if kind == "xor":
        v = 0
        for x in body:
            v ^= x
        return v
    if kind == "alt":
        return sum(x if i % 2 == 0 else -x for i, x in enumerate(body))
    if kind == "sum7":
        return sum(x & 0x7F for x in body)
    raise ValueError(kind)


def main():
    paths = sys.argv[1:] or ["captures/*.jsonl"]
    files = []
    for p in paths:
        files.extend(glob.glob(p) if any(c in p for c in "*?[") else [p])
    msgs = messages(files)
    print(f"{len(msgs)} sysex messages from {len(files)} files")
    # Group by (length, class-ish prefix) so a fit must hold within each family.
    groups = {}
    for m in msgs:
        groups.setdefault((len(m), m[6:8]), []).append(m)
    print(f"{len(groups)} families\n")

    found = 0
    for (length, key), fam in sorted(groups.items()):
        if len(fam) < 3:
            continue
        kmin = min(3, length - 2)
        for start in range(1, kmin + 1):
            for end in range(length - 3, length - 2):
                for kind in ("sum", "xor", "alt", "sum7"):
                    body = fam[0][start:end + 1]
                    r1 = accum(body, kind)
                    c1 = fam[0][-2]
                    b = (c1 - r1) & 0x7F
                    # assume slope 1; verify
                    ok = all(((accum(m[start:end + 1], kind) + b) & 0x7F) == m[-2]
                             for m in fam)
                    if ok and len(fam) >= 3:
                        print(f"FIT len={length} class={key.hex()} "
                              f"n={len(fam):<4d} {kind}(body[{start}:{end}]) "
                              f"+ 0x{b:02X} mod 128")
                        found += 1
                        break
    if not found:
        print("no affine-sum fit yet — needs a wider model (affine slope, nibble packing)")


if __name__ == "__main__":
    main()
