#!/usr/bin/env python3
"""Guided gesture capture.

The capture runs for a fixed schedule; each gesture is announced to the user in
REAL TIME through a macOS notification and speech, because text printed by a
tool call is only visible after the call returns. Do not replace these cues with
print statements alone.

  lumi_guided.py --out captures/002_hold.jsonl
  lumi_guided.py --out captures/003_chord.jsonl --script chord --voice off
"""
from __future__ import annotations

import argparse
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# (offset_seconds, cue text spoken and notified)
SCRIPTS = {
    "tour": [
        (0, "Recording. Rest your hands, then get ready."),
        (3, "One. Press and hold middle C. Wiggle left and right, then vary pressure. Release after eight seconds."),
        (14, "Two. Press C and E together. Hold, then release both."),
        (23, "Three. Play a quick four note run up the keyboard."),
        (31, "Four. Glissando. Drag one finger across five or six keys."),
        (39, "Finished."),
    ],
    "single": [
        (0, "Recording."),
        (3, "Press and hold middle C. Wiggle left and right, vary pressure, then release."),
        (14, "Finished."),
    ],
    "chord": [
        (0, "Recording."),
        (3, "Press C and E together, hold, release."),
        (10, "Now press C, E and G together, hold, release."),
        (18, "Finished."),
    ],
    "idle": [
        (0, "Recording. Do not touch the keyboard."),
        (10, "Finished."),
    ],
}


def notify(text: str, voice: bool) -> None:
    subprocess.Popen([
        "osascript", "-e",
        'display notification "{}" with title "LUMI capture" sound name "Glass"'.format(
            text.replace('"', "'"))
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if voice:
        subprocess.Popen(["say", "-r", "210", text],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--script", default="tour", choices=sorted(SCRIPTS))
    ap.add_argument("--voice", default="on", choices=["on", "off"])
    ap.add_argument("--port", default="LUMI")
    args = ap.parse_args()

    cues = SCRIPTS[args.script]
    total = cues[-1][0] + 2
    cmd = [sys.executable, str(ROOT / "tools" / "lumi_capture.py"),
           "--out", args.out, "--seconds", str(total),
           "--label", args.script, "--port", args.port, "--quiet"]
    print(" ".join(cmd), flush=True)
    proc = subprocess.Popen(cmd)
    start = time.monotonic()
    for offset, text in cues:
        delay = start + offset - time.monotonic()
        if delay > 0:
            time.sleep(delay)
        print(f"[{time.monotonic() - start:6.2f}] {text}", flush=True)
        notify(text, args.voice == "on")
    code = proc.wait()
    print(f"capture exit={code} -> {args.out}", flush=True)
    return code


if __name__ == "__main__":
    raise SystemExit(main())
