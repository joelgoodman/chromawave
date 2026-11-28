# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

An open-source, community-sourced instrument: a standalone app + DAW plugin with
auto-chords, arpeggios and user-authored presets, working with any MIDI controller. It is
an alternative to ROLI Studio Player (ROLI is shutting down), not a clone of it. The
header-only core library, **chromawave** (`core/`), handles device activation (e.g.
arming the LUMI Keys), MIDI → canonical expression events, and MPE / poly-AT / plain
output. Preset format: `docs/adr/001-preset-format.md`. Sound engine (our own; SFZ via
an import bridge for a documented subset): `docs/adr/002-sound-engine.md`. `docs/SPEC.md` is the build
spec — rules, architecture, acceptance baselines, work packages and file ownership. Read
it before non-trivial work. `AGENTS.md` holds the same ground rules in short form.

## Hard rules (violating any is a defect)

- **No invented claims.** Every protocol fact or capability must cite a file in
  `captures/` or a doc in `docs/`. Unverified ideas are labelled hypotheses. If a doc
  contradicts a capture, the capture wins and the doc gets fixed.
- **No firmware/config writes** (flash, firmware packets, device config, factory reset)
  without explicit consent in the conversation. Sending documented query/keepalive
  messages (`endAPIMode`, `requestTopology`, `ping`) is fine.
- **The project is MIT-licensed.** No GPL/AGPL code may be embedded in anything we ship
  (so no Surge XT engine). Check a dependency's licence before adding it.
- **No identifying information, ever.** The repo is public. Never commit anything that
  identifies the owner, a contributor or a physical unit: device serial numbers (also
  bit-packed inside SysEx, e.g. the LUMI topology reply), usernames, home-directory or
  other absolute paths, email addresses, real names beyond the GitHub handle, hostnames,
  IP or MAC addresses, account IDs, location. Use repo-relative paths (scripts locate
  files from `__file__` / the CMake source dir). Redact a capture before committing it
  (same-length placeholders, checksum recomputed; see "Captures") and say so in the
  commit. Commits use the GitHub noreply address. `tools/check.sh` fails on absolute
  home paths and email addresses in tracked files; it cannot spot serials, so check
  new captures and docs yourself.
- **Don't write to LUMI lights** until the LED frame format is decoded (open question).
- **Automated tests never touch hardware** — they run against capture files. Never
  simulate hardware behaviour in tests to make progress; if blocked on a human, say so
  and stop.
- **Nothing from `../tech-stuff`** enters this repo; don't redistribute ROLI binaries,
  firmware, or `.littlefoot` sources. `archive/` is read-only reference — never ship or
  delete it.
- **Interface headers are frozen.** `core/include/chromawave/{canonical,input,router,sysex,arming}.hpp`
  are the contract between work packages. Extend with new headers; changing a signature
  needs an ADR in `docs/adr/NNN-title.md` (template: `000-template.md`) and all callers
  updated in the same change.
- **Never branch on a device name inside the core.** Behaviour follows from declared
  capabilities. Adding a device = profile + captures + capability-matrix row, no core
  changes; needing a core change is an architecture bug to report.
- **Absent dimensions stay absent** (`std::optional`), never defaulted or synthesised.
- **Hardware tests with a human:** ask them to hold a key and reply "down", then capture.
  Don't use timed windows — they have repeatedly failed here.
- Unresolved questions live in `docs/OPEN-QUESTIONS.md`; resolve by capture, then move
  the answer into `docs/PROTOCOL.md` / `docs/EXPRESSION-MODEL.md` and delete the row.

## Commands

Everything at once, from the repo root (what CI runs): `tools/check.sh`.

Core (header-only C++20, CMake ≥ 3.20, run from `core/`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure      # or ./build/test_core directly
./build/chromawave_replay ../captures/029_cold_confirm.jsonl --device lumi   # --device lumi|orchid|<profile id>; profiles load from core/profiles/*.json
```

`test_core` is a single dependency-free binary (custom `CHECK` macro, `test*()` functions
in `core/tests/test_core.cpp`); `test_harmony` is the same style for
`core/tests/test_harmony.cpp`, `test_json` (strict JSON over vendored jsmn) and
`test_profile` (loads `core/profiles/*.json`, replays the baselines through them).
There is no per-test filter — comment out calls in `main`
if you need to isolate one.

Engine (WP-11, run from `engine/`): same CMake commands; six test binaries, same `CHECK`
style: `./build/test_engine` (SFZ loader + WAV decoding), `./build/test_voices` (voices,
expression, capture replay of 002 and 005, no-allocation check), `./build/test_osc`
(oscillator source: the SFZ built-in generators `*sine` etc., SFZ-SUPPORT §5), `./build/test_character`
(oscillator character, `docs/CHARACTER.md`), `./build/test_fallback` (preset fallbacks) and `./build/test_preset`
(preset reader, `engine/include/chromawave/engine/preset.hpp`; reads the examples out of
`docs/PRESET-FORMAT.md` and `docs/HARMONY.md`, so keep those examples valid). The SFZ loader is
`engine/include/chromawave/engine/sfz.hpp` (contract `docs/SFZ-SUPPORT.md`); voices and
expression are `engine.hpp` (contract `docs/PRESET-FORMAT.md`). dr_wav is vendored
unmodified in `engine/third_party/`, jsmn in `core/third_party/` (see each `SOURCE.md`); list any new third-party code in `THIRD_PARTY_NOTICES`.

App shell (WP-4 spike, from the repo root; the first configure downloads the SDKs pinned in
`app/cmake/dependencies.cmake`, so `tools/check.sh` builds only the network-free bridge tests,
in `app/build-tests`):

```bash
cmake -S app -B app/build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build app/build -j
ctest --test-dir app/build --output-on-failure
./app/build/clap_replay "app/build/plugins/Chromawave Spike.clap" captures/002_slide_glide.jsonl --mode clap
cmake --build app/build --target vst3_validator && app/build/validator-build/bin/Debug/validator -e "app/build/plugins/Chromawave Spike.vst3"
```

AU: copy `app/build/plugins/Chromawave Spike.component` to `~/Library/Audio/Plug-Ins/Components/`,
run `auval -v aumu CwSp Chrw`, then remove it. `clap-validator` 0.4.1 (`cargo install --git https://github.com/free-audio/clap-validator --tag 0.4.1`):
`clap-validator validate "app/build/plugins/Chromawave Spike.clap"`.

Python tools (macOS CoreMIDI via `rtmidi`/`mido`, use the repo venv):

```bash
.venv/bin/python tools/lumi_capture.py --list
.venv/bin/python tools/lumi_capture.py --port LUMI --out captures/x.jsonl --seconds 15
.venv/bin/python tools/lumi_analyze.py captures/x.jsonl
.venv/bin/python tools/lumi_arm.py --mode end-only --seconds 15
.venv/bin/python tools/lumi_send.py --command endAPIMode
.venv/bin/python tools/blocks_server.py decode captures/hub_12910_raw.bin
.venv/bin/python tools/usbwatch.py --seconds 60
```

### Definition of done for any change

- `tools/check.sh` passes: it builds core + engine, runs every test binary and enforces
  the table below (CI runs it on macOS and Ubuntu, `.github/workflows/ci.yml`). Counts must
  match exactly, so when you add checks, update this table and `BASELINES` in
  `tools/check.sh` in the same change.
- New behaviour has at least one check whose expected value comes from a capture, not
  from the implementation.
- Replay counts still match for affected captures. Known-good baselines (do not regress):

| check | expected |
|---|---|
| `test_core` | 45 checks, 0 failures |
| `test_harmony` | 143 checks, 0 failures |
| `test_json` | 82 checks, 0 failures |
| `test_profile` | 222 checks, 0 failures |
| engine `test_engine` | 231 checks, 0 failures |
| engine `test_voices` | 84 checks, 0 failures |
| engine `test_preset` | 133 checks, 0 failures |
| engine `test_osc` | 82 checks, 0 failures |
| engine `test_fallback` | 52 checks, 0 failures |
| engine `test_character` | 107 checks, 0 failures |
| app `test_bridge` | 49 checks, 0 failures |
| `chromawave_replay captures/029_cold_confirm.jsonl --device lumi` | 112 messages → 112 events |
| `chromawave_replay captures/002_slide_glide.jsonl --device lumi` | 578 events, 562 with `press=` |
| `chromawave_replay captures/034_orchid_bidir.jsonl --device orchid` | 18 events, 6 note-offs (`off`), every one `id >= 0` and none with `lift` (ADR 005) |

- New protocol facts go into `docs/PROTOCOL.md` with the capture cited.

## Architecture

```
device bytes ──InputAdapter──▶ NoteEvent ──NoteRouter──▶ MPE / PolyAT / Plain MIDI
     ▲                             ▲
  Arming (keepalive)        Harmony (chord/arp/scale, host-side)
```

| layer | file |
|---|---|
| model: `NoteEvent`, capability enums, `DeviceProfile`, part roles | `core/include/chromawave/canonical.hpp` |
| codec: ROLI SysEx build/verify, 7-bit LSB-first bit packing, checksum | `core/include/chromawave/sysex.hpp` |
| activation: device state machine, `endAPIMode` keepalive | `core/include/chromawave/arming.hpp` |
| input: MIDI → canonical, one adapter driven by capabilities | `core/include/chromawave/input.hpp` |
| output: canonical → MPE / poly-AT / plain | `core/include/chromawave/router.hpp` |
| harmony: scale / chord / arp on `NoteEvent`s, beat-clocked by the host (`docs/HARMONY.md`) | `core/include/chromawave/harmony.hpp` |

Transport (ports, timestamps) belongs to the host app, not the core. The planned app shell
plugin/standalone (`app/`) consumes the core and must not modify it. The capability model
in `docs/EXPRESSION-MODEL.md` is the design contract — design against it, not one device.

Non-obvious facts that shape the code:

- **The LUMI is inert on USB until armed.** It emits nothing until the host sends
  `endAPIMode` (`F0 00 21 10 77 7D 01 02 00 60 F7`) every ~200 ms, plus `requestTopology`
  once. `beginAPIMode` puts it in raw-touch mode (no notes) — don't use it. Evidence:
  `captures/029_cold_confirm.jsonl`.
- **LUMI is 4D, not 5D**: no slide/timbre, `CC74` never sent. Press = channel pressure
  (`D0`); the poly-AT setting produces *no* pressure. Glide = per-note pitch bend through
  a 48-semitone range with **no RPN sent**, so range comes from the profile.
- **Events carry their kind** (`NoteEvent::kind`: On / Update / Off, ADR 005). Never infer a
  note-off from `lift`: `lift` is set only on devices that declare `NOTE_OFF_VELOCITY`.
- **Note identity is keyed by (channel, pitch)**, not channel — Orchid sends multi-note
  chords on one channel, and a chord appears on both ch1 and ch3 (parts must not be merged).
- Channel pressure and program change are **2-byte** messages; the replay parser once
  dropped all 562 pressure events by assuming 3 bytes.
- Device profiles are data: `core/profiles/*.json`, read by `core/include/chromawave/profile.hpp`
  (`profile::parse`, `Registry::match`, `applyRoles`). Every profile must list `evidence`
  files and declare every capability; there is no S49 profile until it is captured.
  `chromawave_replay` loads them too (`--profiles <dir>` to override); there is no S49
  profile, so `--device s49` is an error until WP-6 captures exist.

## Captures

`captures/*.jsonl` are the regression corpus and the only admissible evidence. Format:
an optional `{"kind":"header",...}` line, then one event per line with `t_host`,
`t_delta`, raw `bytes` (SysEx kept whole), `n`. Never normalise or edit captures; add new
ones with `lumi_capture.py`. One owner-approved exception (2026-11-27): the test units'
serial numbers were replaced everywhere, history included, with same-length placeholders
`LKBDXXXXXXXXXXXX` (LUMI) and `IXXXXXXXXXXXXXXX` (Orchid). In the LUMI topology SysEx the
packed bits were swapped and the checksum recomputed; nothing else changed and every replay
output is byte-identical. Redact a new capture's serials the same way before committing it.

## Parallel work

SPEC §8 assigns work packages (WP-1…WP-10) to disjoint path sets — one owner per path set;
don't edit outside yours. `[HW]` packages need a human and a device; don't start them
autonomously. Report format (appended to the package's doc): What changed · Files · Tests
run and result · Captures added · Open questions · Confidence (with evidence).
