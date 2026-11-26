#!/usr/bin/env python3
"""Summarise a lumi_capture.py JSONL capture without interpreting it away.

Reports the raw message vocabulary first (status x channel x controller), then
the note/channel allocation, then SysEx. Everything printed is derived from the
recorded bytes; no defaults are assumed.
"""
from __future__ import annotations

import argparse
import collections
import json


def load(path):
    with open(path) as fh:
        return [json.loads(line) for line in fh if line.strip()]


def pitchbend(b):
    return (b[2] << 7) | b[1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("capture")
    ap.add_argument("--events", type=int, default=24, help="note events to list")
    ap.add_argument("--sysex", type=int, default=8, help="distinct sysex bodies to list")
    args = ap.parse_args()

    recs = load(args.capture)
    header = next((r for r in recs if r.get("kind") == "header"), {})
    ev = [r for r in recs if "bytes" in r]
    print(f"# {args.capture}  label={header.get('label')!r} port={header.get('port')!r}")
    if not ev:
        print("# no events captured")
        return
    print(f"# {len(ev)} events, span {ev[-1]['t_host'] - ev[0]['t_host']:.2f}s\n")

    by_status = collections.Counter(r.get("status") or
                                    ("sysex" if r["bytes"][0] == 0xF0 else "raw")
                                    for r in ev)
    print("status counts:")
    for name, n in by_status.most_common():
        print(f"  {name:18s} {n}")

    chan = collections.defaultdict(collections.Counter)
    for r in ev:
        b = r["bytes"]
        if b and b[0] < 0xF0:
            chan[r["status"]][r["channel"]] += 1
    print("\nchannels per status:")
    for status, counter in chan.items():
        print(f"  {status:18s} " + ", ".join(f"ch{c}:{n}" for c, n in sorted(counter.items())))

    ccs = collections.defaultdict(lambda: collections.defaultdict(set))
    for r in ev:
        b = r["bytes"]
        if r.get("status") == "cc":
            ccs[r["channel"]][b[1]].add(b[2])
    if ccs:
        print("\ncontrol changes (channel -> cc -> min..max / count of distinct values):")
        for c in sorted(ccs):
            for cc in sorted(ccs[c]):
                vals = ccs[c][cc]
                print(f"  ch{c:<2d} cc{cc:<3d} n={len(vals):<4d} min={min(vals)} max={max(vals)}")

    bends = collections.defaultdict(list)
    for r in ev:
        if r.get("status") == "pitchbend":
            bends[r["channel"]].append(pitchbend(r["bytes"]))
    if bends:
        print("\npitch bend (14-bit, centre 8192):")
        for c in sorted(bends):
            v = bends[c]
            print(f"  ch{c:<2d} n={len(v):<4d} min={min(v)} max={max(v)} "
                  f"range={min(v)-8192}..{max(v)-8192}")

    press = collections.defaultdict(list)
    for r in ev:
        if r.get("status") in ("channel_pressure", "poly_pressure"):
            press[(r["status"], r["channel"])].append(r["bytes"][-1])
    if press:
        print("\npressure:")
        for (status, c), v in sorted(press.items()):
            print(f"  {status:18s} ch{c:<2d} n={len(v):<4d} min={min(v)} max={max(v)}")

    notes = [r for r in ev if r.get("status") in ("note_on", "note_off")]
    print(f"\nnote events: {len(notes)} (showing first {args.events})")
    for r in notes[: args.events]:
        b = r["bytes"]
        print(f"  t={r['t_host']:8.4f} ch{r['channel']:<2d} {r['status']:9s} "
              f"note={b[1]:3d} vel={b[2]:3d}")

    if notes:
        on = collections.Counter()
        off = collections.Counter()
        for r in notes:
            b = r["bytes"]
            if r["status"] == "note_on" and b[2] > 0:
                on[(r["channel"], b[1])] += 1
            else:
                off[(r["channel"], b[1])] += 1
        hanging = on - off
        print(f"\ndistinct sounding notes: {len(on)}; note-on without matching off: "
              f"{sum(hanging.values())}")
        print("channels used for note-on:", sorted({c for c, _ in on}))
        if on:
            print("note range:", min(n for _, n in on), "-", max(n for _, n in on))
        else:
            print("note range: (no note-on in this capture)")
        velocities = [r["bytes"][2] for r in notes if r["status"] == "note_on" and r["bytes"][2]]
        if velocities:
            print(f"velocities: min={min(velocities)} max={max(velocities)}")

    sx = collections.Counter()
    for r in ev:
        b = r["bytes"]
        if b and b[0] == 0xF0:
            sx[tuple(b)] += 1
    if sx:
        print(f"\nsysex: {sum(sx.values())} messages, {len(sx)} distinct")
        for body, n in sx.most_common(args.sysex):
            hexs = " ".join(f"{x:02X}" for x in body[:28])
            print(f"  n={n:<4d} len={len(body):<4d} {hexs}{' ...' if len(body) > 28 else ''}")


if __name__ == "__main__":
    main()
