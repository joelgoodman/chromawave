#!/usr/bin/env python3
"""Watch the USB tree for changes, to catch failed/intermittent enumeration.

Polls `ioreg -p IOUSB -w0` and records every distinct snapshot with a timestamp.
Also samples the audio device list, since a device may enumerate as USB audio but
not as MIDI.

  usbwatch.py --seconds 60 --out captures/usbwatch.txt
"""
import argparse
import hashlib
import subprocess
import time


def snap():
    return subprocess.run(["ioreg", "-p", "IOUSB", "-w0"],
                          capture_output=True, text=True).stdout


def audio():
    return subprocess.run(["system_profiler", "SPAudioDataType"],
                          capture_output=True, text=True).stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=60)
    ap.add_argument("--out", default="captures/usbwatch.txt")
    args = ap.parse_args()

    fh = open(args.out, "w")
    t0 = time.time()
    last = None
    last_audio = None
    changes = 0
    while time.time() - t0 < args.seconds:
        s = snap()
        h = hashlib.sha1(s.encode()).hexdigest()
        if h != last:
            changes += 1
            fh.write(f"\n===== {time.time() - t0:7.2f}s change #{changes}\n{s}")
            fh.flush()
            last = h
        time.sleep(0.2)
    fh.write("\n===== audio sample\n" + audio())
    fh.close()
    print(f"changes={changes} -> {args.out}")


if __name__ == "__main__":
    main()
