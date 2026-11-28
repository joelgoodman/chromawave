#!/usr/bin/env bash
# ADR 003 gate row 4: the standalone opens CoreMIDI ports and plays.
# Starts a virtual CoreMIDI source (midi_send), launches the standalone with its event
# log on, plays a capture into it, stops the app and summarises what the plugin received
# (the plugin flushes its log while running). The app plays through the default
# audio output while this runs.
#
#   app/tools/standalone_gate.sh [build-dir] [capture]
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="${1:-$ROOT/app/build}"
CAPTURE="${2:-$ROOT/captures/002_slide_glide.jsonl}"
APP="$BUILD/plugins/Chromawave Spike.app/Contents/MacOS/Chromawave Spike"
OUT="${TMPDIR:-/tmp}/chromawave_standalone_gate"
mkdir -p "$OUT"
rm -f "$OUT/events.jsonl"

"$BUILD/midi_send" "$CAPTURE" --wait 6 > "$OUT/midi_send.log" 2>&1 &
sender=$!
sleep 1
CHROMAWAVE_EVENT_LOG="$OUT/events.jsonl" "$APP" > "$OUT/app.log" 2>&1 &
app=$!
wait "$sender"
cat "$OUT/midi_send.log"
sleep 2   # the plugin flushes its log every 500 ms (plugin.cpp)
kill "$app" 2>/dev/null
wait "$app" 2>/dev/null

echo "--- app log (audio / MIDI lines)"
grep -i -E "audio|midi|coreaudio|device|error" "$OUT/app.log" | head -20
echo "--- plugin event log"
if [ ! -s "$OUT/events.jsonl" ]; then echo "no event log written"; exit 1; fi
head -1 "$OUT/events.jsonl"
echo "events in:  $(grep -c '"dir":"in"' "$OUT/events.jsonl")"
echo "midi in:    $(grep '"dir":"in"' "$OUT/events.jsonl" | grep -c '"type":10,')"
echo "notes on:   $(grep '"dir":"note"' "$OUT/events.jsonl" | grep -v -E 'pressure|bend|lift' | grep -c .)"
echo "pressure:   $(grep '"dir":"note"' "$OUT/events.jsonl" | grep -c '"pressure"')"
echo "note-offs:  $(grep '"dir":"note"' "$OUT/events.jsonl" | grep -c '"lift"')"
echo "peak records: $(grep -c '"dir":"peak"' "$OUT/events.jsonl"), max output peak: $(grep '"dir":"peak"' "$OUT/events.jsonl" | sed 's/.*"value":\([0-9.e-]*\).*/\1/' | sort -g | tail -1)"
