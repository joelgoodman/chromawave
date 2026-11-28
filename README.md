# Chromawave

An open-source instrument for MIDI and MPE controllers: a standalone app and DAW plugin
with its own sound engine, scales, chords, arpeggios and user-authored presets. Per-note
expression (pressure, glide, slide, lift) is used when the controller sends it; when it
doesn't, a preset says what replaces it. MIT-licensed.

## Status: pre-release

There is no app release, installer or plugin binary yet. What exists today is source
code with tests. Everything below is enforced by `tools/check.sh`, which CI runs on macOS
and Ubuntu (`.github/workflows/ci.yml`).

Works today, as libraries:

| part | what it does | evidence |
|---|---|---|
| core (`core/`, header-only C++20) | turns device MIDI into canonical per-note events (keyed by channel and pitch) and back out as MPE, poly aftertouch or plain MIDI; activates devices that need it; device behaviour comes from JSON profiles, not device names in code | `test_core`, `test_profile`; capture replays below |
| harmony (`core/include/chromawave/harmony.hpp`) | scale quantise, chords and arpeggiator on canonical events, clocked by the host | `test_harmony`; `docs/HARMONY.md` |
| sound engine (`engine/`) | sample voices and an oscillator source (sine, saw, square, triangle, noise) through one voice core, with per-voice filter and pitch following recorded pressure and glide | `test_voices`, `test_osc`; SPEC WP-11 |
| SFZ import | parses `.sfz` files and translates a documented opcode subset; WAV samples only (FLAC and Ogg Vorbis not implemented) | `test_engine`; `docs/SFZ-SUPPORT.md` |
| presets | reads and validates `*.preset.json` and applies fallbacks for missing dimensions; saving is not implemented | `test_preset`, `test_fallback`; `docs/PRESET-FORMAT.md` |

In progress or missing:

* **App and plugin**: a spike in `app/` builds a CLAP instrument on the core and engine,
  wrapped to VST3, AUv2 and standalone, with a WebView GUI. It passes `clap-validator`,
  the VST3 validator and `auval`. The plugin framework decision (ADR 003) is accepted;
  the GUI decision (ADR 004) is still `proposed`, and playing a controller through the
  plugin is not yet proven (`docs/SPEC.md` WP-4, §7.1). The spike targets macOS 11.0 or
  later (`app/CMakeLists.txt`).
* **Device doctor** (identify a controller, report its capabilities, record captures):
  not started.
* **Bundled sounds**: none chosen yet (`docs/RELEASE-READINESS.md` §1).
* What a public release still needs is tracked in `docs/RELEASE-READINESS.md`.

## Devices

| device | status | notes |
|---|---|---|
| ROLI LUMI Keys | supported at core level | activated without vendor software; pressure, per-note glide, lift; no slide (`docs/PROTOCOL.md`, `docs/DEVICE-MODEL.md`). One unit on one firmware version measured so far |
| Telepathic Instruments Orchid | supported for channel 1 (performance) and channel 3 (chords) | no per-note expression; bass and drum channels not yet captured (`docs/devices/orchid.md`) |
| Native Instruments Kontrol S49 Mk3 | not supported | no capture yet |
| other MIDI / MPE controllers | untested | there is no generic profile and no capability auto-discovery yet (`docs/RELEASE-READINESS.md` §5, `docs/OPEN-QUESTIONS.md` #8) |

Each supported device has a profile in `core/profiles/` that cites the captures it is
based on. The capability model is `docs/EXPRESSION-MODEL.md`.

## Build and test

Requirements: CMake 3.20 or later and a C++20 compiler. Everything at once, from the repo
root (what CI runs):

```bash
tools/check.sh
```

It builds `core/` and `engine/`, plus the app's network-free bridge tests, runs every
test binary, checks each binary's exact check count and the capture replay counts, and
fails on home-directory paths or email addresses in tracked files.

Core only (from `core/`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/chromawave_replay ../captures/029_cold_confirm.jsonl --device lumi
```

The engine (from `engine/`) uses the same three CMake commands; its test binaries are
`test_engine`, `test_voices`, `test_osc`, `test_preset` and `test_fallback`. Full plugin
build instructions (the first configure downloads pinned SDKs) are in `CLAUDE.md`
"Commands".

Tests never touch hardware: they replay recorded MIDI from `captures/`. Current
baselines:

| check | expected |
|---|---|
| `chromawave_replay captures/029_cold_confirm.jsonl --device lumi` | 112 messages, 112 events |
| `chromawave_replay captures/002_slide_glide.jsonl --device lumi` | 578 events, 562 with pressure |
| `chromawave_replay captures/034_orchid_bidir.jsonl --device orchid` | 18 events, every note-off matched |

The per-binary check counts are in `CLAUDE.md` and `tools/check.sh`.

The Python capture and analysis tools in `tools/` are for development, need macOS
CoreMIDI and the `rtmidi` / `mido` packages; whether any of them ships is undecided
(`docs/RELEASE-READINESS.md` §1).

## Repository layout

```
core/       chromawave_core: header-only C++20 expression core, profiles, tests, replay tool
engine/     sound engine: voices, oscillators, SFZ import, presets, tests
app/        app / plugin shell (WP-4 spike)
captures/   recorded MIDI (JSONL): the regression corpus and the evidence for device facts
docs/       build spec (SPEC.md), protocol, expression model, formats, ADRs
tools/      check script; Python capture, analysis and device tools
re/         notes and scripts from protocol analysis (reference only)
archive/    checksum manifest only (reference, never shipped)
```

Start with `docs/SPEC.md` for the architecture, rules and work packages.

## Licence

MIT, see `LICENSE`. Vendored third-party code (jsmn, dr_wav) and its licences are listed
in `THIRD_PARTY_NOTICES`.

## Contributing

Read `AGENTS.md` (short form) and `CLAUDE.md` (full rules) first. In brief:

* Every protocol fact or device capability cites a capture in `captures/` or a document in
  `docs/`; anything unverified is labelled a hypothesis.
* No GPL/AGPL code in anything that ships; check a dependency's licence before adding it
  and list it in `THIRD_PARTY_NOTICES`.
* Device support is data: a profile, captures and a capability-matrix row, with no
  device-specific branches in the core.
* No firmware or device-config writes, and no vendor binaries, firmware or content.
* Nothing that identifies a person or a physical unit is committed. Redact captures
  before committing them: replace serial numbers (also packed inside SysEx) with
  same-length placeholders and recompute the checksum (`CLAUDE.md` "Captures").
* `tools/check.sh` must pass; new behaviour needs a check whose expected value comes from
  a capture.

Unresolved questions are in `docs/OPEN-QUESTIONS.md`.
