#!/usr/bin/env python3
"""sym.py <addr> [addr...] -- print enclosing symbol (nearest preceding) for each address."""
import sys, subprocess, bisect, os

HERE = os.path.dirname(os.path.abspath(__file__))   # re/, wherever the repo lives

def load():
    out = subprocess.run(["nm", "-arch", "arm64", "-n", os.path.join(HERE, "rhd.bin")],
                         capture_output=True, text=True).stdout
    syms = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            try:
                a = int(parts[0], 16)
            except ValueError:
                continue
            syms.append((a, parts[2]))
    syms.sort()
    return syms

syms = load()
addrs = [s[0] for s in syms]

for arg in sys.argv[1:]:
    a = int(arg, 16)
    i = bisect.bisect_right(addrs, a) - 1
    base, name = syms[i]
    dem = subprocess.run(["c++filt", "-n", name], capture_output=True, text=True).stdout.strip()
    print(f"{a:#x}  ->  {base:#x} +{a-base:#x}  {dem[:200]}")
