# chromawave_core

Header-only C++20 expression core. No JUCE, no audio, no plugin host — it turns
device MIDI into canonical events and back out in whatever form a synth wants.

Design contract: `../docs/EXPRESSION-MODEL.md`. Protocol facts: `../docs/PROTOCOL.md`.

## Headers

| header | role |
|---|---|
| `chromawave/canonical.hpp` | `NoteEvent`, capability enums, `DeviceProfile`, part roles |
| `chromawave/sysex.hpp` | ROLI packet builder, 7-bit bit packing, checksum (+ verify) |
| `chromawave/arming.hpp` | activation state machine, `endAPIMode` keepalive |
| `chromawave/input.hpp` | MIDI → canonical, one adapter driven by capabilities |
| `chromawave/router.hpp` | canonical → MPE / poly-AT / plain MIDI |

## Build and test

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

`test_core` is dependency-free: 45 checks, with expected bytes taken from the
capture corpus (`../captures/`), not from the implementation.

## Replay real captures

```
./build/chromawave_replay ../captures/029_cold_confirm.jsonl --device lumi
./build/chromawave_replay ../captures/034_orchid_bidir.jsonl --device orchid
./build/chromawave_replay ../captures/002_slide_glide.jsonl  --device lumi   # 562 pressure events
```

Device profiles are loaded from `profiles/*.json` (path compiled in by CMake;
override with `--profiles <dir>`). `--device` takes a profile id or the alias
`lumi` / `orchid`. There is no S49 profile until it is captured, so `--device s49`
exits with an error.

Replay is the acceptance mechanism: if a change breaks parsing of a real capture,
it shows up as a count or an unmatched note id, not as a unit-test opinion.

## Bugs the corpus caught immediately

1. **Polyphonic single-channel notes.** The first input adapter kept one active
   note per channel; Orchid sends three-note chords on one channel, so two
   note-offs came back with `id=-1`. Now keyed by (channel, pitch).
2. **2-byte messages.** The replay parser assumed 3-byte messages and silently
   dropped all 562 channel-pressure events in the LUMI capture. Channel pressure
   and program change are 2 bytes.

## Not here yet

* Device profile registry (profiles are currently constructed in tests/replay).
* Config writes (`0x76` addressing still unresolved).
* LED frames (`0x30`/`0x50`, `10 02`) — decode before writing anything.
* App shell / plugin (SPEC WP-4); that consumes this core, it does not live in it.
