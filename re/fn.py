#!/usr/bin/env python3
"""fn.py <start-hex> [stop-hex] [textfile]
Print disassembly lines for [start, stop) from the pre-generated text.txt.
If stop is omitted, use the next symbol address."""
import sys, subprocess, bisect, os

HERE = os.path.dirname(os.path.abspath(__file__))   # re/, wherever the repo lives

TEXT = os.path.join(HERE, "text.txt")

def syms():
    out = subprocess.run(["nm", "-arch", "arm64", "-n", os.path.join(HERE, "rhd.bin")],
                         capture_output=True, text=True).stdout
    r = []
    for line in out.splitlines():
        p = line.split()
        if len(p) >= 3:
            try:
                r.append(int(p[0], 16))
            except ValueError:
                pass
    r.sort()
    return r

start = int(sys.argv[1], 16)
if len(sys.argv) > 2 and sys.argv[2] not in ('-', ''):
    stop = int(sys.argv[2], 16)
else:
    s = syms()
    i = bisect.bisect_right(s, start)
    stop = s[i]

lines = open(TEXT).read().splitlines()
out = []
for line in lines:
    if ':' not in line:
        continue
    head = line.split(':')[0].strip()
    if len(head) < 8:
        continue
    try:
        a = int(head, 16)
    except ValueError:
        continue
    if start <= a < stop:
        out.append(line)
print("\n".join(out))
print(f"# {len(out)} instructions, {start:#x}..{stop:#x}")
