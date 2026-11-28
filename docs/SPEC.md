# SPEC — hardware-independent expressive controller software

**Status:** living specification. Entry point for any agent or swarm working on this
repo. Version 1, 2026-11-26.

**Audience:** agents with no prior conversation context. Everything needed to work
is either in this file or in a file it names. If something here contradicts a
capture, the capture wins and this file must be corrected.

---

## 1. Product

Software that lets expressive and multi-part MIDI controllers drive virtual
instruments, independent of the manufacturer's cloud, driver, or host application.

Three deliverables, in dependency order:

1. **`chromawave_core`** — header-only C++20 library: device activation, MIDI → canonical
   expression events, canonical → MIDI output (MPE / poly-AT / plain), definitions
   of device capability profiles. No JUCE, no audio, no UI, no hardware calls.
2. **A plugin + standalone app** (framework per WP-4) that hosts `chromawave_core`, plays the
   user's instrument content, and exposes chord/arp/scale on the host side.
3. **A device doctor** — identifies a connected controller, reports its capabilities
   and activation state, and records captures for support.

Explicit non-goals: custom device firmware, reimplementing vendor ecosystems (NKS,
Dashboard, Pistil), redistributing vendor binaries or content.

Why the project exists: the primary target device (ROLI LUMI Keys) is **inert on
USB until a host arms it**, and the vendor is winding down. That was proven, not
assumed; see §4.

---

## 2. Hard rules

Violating any of these is a defect, regardless of test results.

1. **No invented claims.** Every protocol fact or capability must cite a file in
   `captures/` or a document in `docs/`. Mark hypotheses as hypotheses. If you
   cannot cite it, it is not a fact yet.
2. **No firmware operations.** Never flash, never send a firmware packet, never
   write device config, never factory-reset, without explicit human consent in the
   conversation. Reading and sending documented query/keepalive messages is allowed.
3. **No hardware operation in automated tests.** Tests run against capture files.
4. **Nothing from `../tech-stuff` enters this repo.** No decryption tooling, no
   patched binaries, no vendor content.
5. **Do not redistribute** vendor binaries, firmware images, or `.littlefoot`
   sources. Facts measured from them may be reimplemented.
6. **`archive/` is read-only reference.** Never ship it, never delete it.
7. **Interface changes require an ADR.** `core/include/chromawave/*.hpp` are the contract
   between parallel work packages. Changing a signature means: write
   `docs/adr/NNN-title.md`, explain the migration, update all callers in the same
   change.
8. **Prompt humans, don't time them.** When a test needs a human at the keyboard,
   ask them to hold a key and reply "down", then capture; do not assume they acted
   inside a timed window. Timed prompts have failed repeatedly on this project.

---

## 3. Repository map

```
archive/          imaged vendor apps + SHA256SUMS. Reference only, never shipped.
captures/         timestamped JSONL captures — the regression corpus and the evidence
docs/             this spec, protocol, device model, expression model, preservation
docs/devices/     one profile document per device
re/               static analysis of the ROLI driver (read-only findings)
tools/            Python: capture, analyse, encode/send, arm, blocks-server, usbwatch
tools/check.sh    builds everything, runs every test, enforces the baselines (CI runs it)
core/             header-only C++20 core + profiles + tests + replay tool
engine/           header-only sound engine (samples, oscillator, character) + tests
app/              plugin / standalone shell (WP-4 spike) + GUI + gate harnesses
.github/          CI workflow running tools/check.sh on macOS and Ubuntu
```

Read in this order: `docs/SPEC.md` (this) → `docs/EXPRESSION-MODEL.md` →
`docs/PROTOCOL.md` → `docs/DEVICE-MODEL.md` → `docs/devices/*.md`.

---

## 4. State of knowledge

### 4.1 Carrier facts (measured)

**ROLI LUMI Keys** — `VID 0x2AF4, PID 0x0E00`, USB product string `LUMI Keys BLOCK`,
firmware **1.3.9**, serial `LKBDXXXXXXXXXXXX`; reports itself as
`ROLI Piano M (6x3)` / `type=lightkey`.

* **4D, not 5D:** strike, glide, press, lift. There is **no slide/timbre axis**;
  ROLI's own material says the slide gesture is Seaboard-only. `CC74` is never sent.
* MPE lower zone, member channels **2–16**, one note per channel.
* Press = **channel pressure** (`D0`), ~20 msg/s per held note. The
  `Pressure Tracking = Poly Aftertouch` option produces **no pressure at all**
  (measured A/B), so `A0` must not be relied on for this device.
* Glide = **per-note pitch bend**, magnitude set by `Key Pitch Bend Amount` in
  **semitones**, transmitted through `Pitch Bend Range` (48). One semitone = ±170
  counts. **No RPN is ever sent**, so the range must be known out of band.
* Bend and pressure are gated **per keybed mode** (Mode 1 Rainbow / 2 Pro /
  3 Piano / 4 Stage); Mode 2 suppresses bend, Mode 4 suppresses pressure.
* **The device emits nothing until armed.** With drivers unloaded and a key held:
  zero events. See §4.2.
* Lights: per-key messages observed (`0x30`/`0x50` 23-byte frames on key down/up,
  `10 02` 20-byte animation frames at ~22 Hz). Format **not yet decoded**; do not
  write to lights before decoding.

**Kontrol S49 Mk3** — not yet captured (hardware arrives ~2026-11-29).

* Fatar keybed with **polyphonic aftertouch** (`A0`), single channel; no MPE zones.
* Glide is a **global pitch wheel**; Touch Strip defaults to `CC11`.
* Light Guide exists but is **assumed not MIDI-writable** (unverified; verify by
  capture before designing around it).
* On-device Scale / Chord / Arp ("Play Assist"); chord/scale definitions not exposed.
* MIDI 2.0 capable; must be in **MIDI mode**, not NKS integration.

**Orchid** (Telepathic Instruments) — `VID 0x37BE, PID 0x0001`, firmware **4.0.1**,
serial `IXXXXXXXXXXXXXXX`, class-compliant **MIDI 1.0**, no arming.

* **Four parts, four channels:** 1 Performance, 2 Bass, 3 Chord, 4 Drums.
* A chord is transmitted **simultaneously on ch1 and ch3**; parts must not be merged.
* **No expression at all**: pitch, velocity, channel only.
* On-device chord engine is **not reachable over MIDI** (vendor-documented).
* Activation is a **user-selected USB mode at boot**; until chosen, the device does
  not enumerate as USB at all (measured).
* Possible transport stall when clock source is External and no clock arrives
  (sounds locally, emits no MIDI) — **probable, not proven**.

### 4.2 Arming (the critical finding)

The LUMI's USB-MIDI endpoint is a normal class-compliant endpoint owned by
`com.apple.AppleMIDIUSBDriver`, and it exists whether or not any ROLI process runs.
The device nonetheless stays dormant. The driver keeps Blocks traffic flowing and
the device infers "host present" from that traffic.

**Reproducible arming, no vendor software:**

```
F0 00 21 10 77 7D 01 02 00 60 F7     endAPIMode, sent every ~200 ms
F0 00 21 10 77 00 01 01 00 5D F7     requestTopology, once at start
```

Verified cold: LaunchAgent booted out, `pgrep` = 0, keepalive started from silence,
**57 note-ons / 55 note-offs, 9 distinct notes, 7 channels, velocity 7–127** in 15 s
(`captures/029_cold_confirm.jsonl`). `beginAPIMode` puts the device into raw-touch
mode instead (SysEx frames, no notes); use `endAPIMode`.

### 4.3 SysEx format (needed to build packets)

```
F0 00 21 10 77 <deviceIndex> <payload…> <checksum> F7
```

* Payload is a bit stream packed **LSB-first into 7-bit bytes**; final byte padded.
* Checksum over the payload: `c = len(payload); for b: c = (3c + b) & 0xFF; chk = c & 0x7F`.
  Verified on **1,388 / 1,388** captured messages.
* `deviceCommandMessage` = type `0x01`, then a 9-bit command. Commands seen:
  `0x00` beginAPIMode, `0x01` requestTopology, `0x02` endAPIMode, `0x03` ping.
* The 2016 published `deviceCommand` set does **not** elicit replies from this device
  besides the keepalive behaviour above; do not assume the old protocol wholesale.

---

## 5. Architecture

```
   device bytes                     canonical                    synth bytes
 ┌──────────────┐   InputAdapter   ┌───────────┐   NoteRouter   ┌────────────┐
 │ MIDI / SysEx │ ───────────────▶ │ NoteEvent │ ─────────────▶ │ MPE        │
 └──────────────┘                  └───────────┘                │ PolyAT     │
        ▲                                ▲                      │ Plain      │
        │                                │                      └────────────┘
   Arming (keepalive)            Harmony (chord/arp/scale)
```

Layers, bottom-up:

| layer | responsibility | file |
|---|---|---|
| transport | open ports, timestamps, raw bytes | host app (plugin framework / CoreMIDI), not core |
| activation | device state machine, keepalive, doctor states | `core/include/chromawave/arming.hpp` |
| codec | ROLI packet build/verify, bit packing | `core/include/chromawave/sysex.hpp` |
| input | MIDI bytes → `NoteEvent`, capability-driven | `core/include/chromawave/input.hpp` |
| model | `NoteEvent`, capabilities, profiles, part roles | `core/include/chromawave/canonical.hpp` |
| harmony | chords/arp/scale, host-side, bypassable | `core/include/chromawave/harmony.hpp` (contract `docs/HARMONY.md`) |
| output | `NoteEvent` → MPE / poly-AT / plain | `core/include/chromawave/router.hpp` |
| sound | `NoteEvent` → audio: sample + synth voices on one voice core; SFZ import bridge (ADR 002) | to be built (`engine/`) |

The **capability model is the contract**: `docs/EXPRESSION-MODEL.md`. Devices declare
what they have; behaviour follows from that. Never branch on a device name inside
the core.

### 5.1 Canonical event

```cpp
struct NoteEvent {
    int id;                          // stable per note instance
    double pitch;                    // includes bend, MIDI note units
    float velocity;                  // strike 0..1
    std::optional<float> pressure;   // press 0..1
    std::optional<float> bendSemis;  // per-note glide
    std::optional<float> timbre;     // slide 0..1 (absent on every current device)
    std::optional<float> lift;       // release velocity 0..1
    uint8_t part; PartRole role;
};
```

Rules: absent dimensions are **not** filled with defaults and never synthesised into
fake events. `id` is stable from note-on to note-off; identity is tracked per
**(channel, pitch)**, because polyphonic single-channel devices exist.

### 5.2 Capabilities

`Press{POLY_AT, CHANNEL_AT, BOTH, NONE}`, `Glide{PER_NOTE_BEND, GLOBAL_WHEEL, NONE}`,
`Slide{PER_NOTE_TIMBRE, GLOBAL_CC, NONE}`, `Lift{NOTE_OFF_VELOCITY, NONE}`,
`Zones{SINGLE, MPE_LOWER, MPE_UPPER, MULTI_PART}`, `Lights{PER_KEY_WRITABLE, PASSIVE, NONE}`,
`Harmony{ON_DEVICE, HOST_ONLY}`, `Activation{NONE, SEND_KEEPALIVE, USER_SELECT_MODE, VENDOR_AGENT}`.

Each dimension is **native / emulated / absent**, and the UI must say which.

---

## 6. Device profiles

A profile is data, one file per device, each citing the captures that justify it.

```json
{
  "id": "roli-lumi-keys",
  "match": { "vid": "0x2AF4", "pid": "0x0E00", "name_contains": "LUMI Keys" },
  "activation": { "kind": "SEND_KEEPALIVE",
                  "packet_hex": "F0002110777D01020060F7",
                  "period_ms": 200, "topology_hex": "F000211077000101005DF7" },
  "capabilities": { "press": "CHANNEL_AT", "glide": "PER_NOTE_BEND",
                    "slide": "NONE", "lift": "NOTE_OFF_VELOCITY",
                    "zones": "MPE_LOWER", "lights": "PASSIVE",
                    "harmony": "HOST_ONLY", "config": "DEVICE_ONLY" },
  "bend_range_semitones": 48,
  "channel_roles": {},
  "notes": "Bend magnitude is semitones; gated per keybed mode; no RPN."
}
```

Adding a device = profile file + captures + a row in the capability matrix, **no core
changes**. If a device needs a core change, that is an architecture bug: report it.

---

## 7. Acceptance criteria

### 7.1 Definition of done (product)

1. A cold machine with no vendor software can play the LUMI through the plugin.
   *Proven at core level (`029`); not yet proven through the plugin.*
2. A second unit, or a different firmware revision, behaves the same — or the
   difference is detected and reported by the device doctor.
3. Poly-AT device → MPE output preserves per-note pressure (S49 path).
4. Every claimed capability is backed by a capture in `captures/`.
5. The corpus replays in CI with exact expected counts, no hardware attached.
6. No firmware change is required for any shipped feature.

### 7.2 Definition of done (any change)

* `cd core && cmake --build build && ctest --test-dir build --output-on-failure` passes.
* New behaviour has at least one check with an expectation taken from a capture.
* `./build/chromawave_replay <capture> --device <id>` produces the documented counts for
  the captures it touches.
* Any new protocol fact is written into `docs/PROTOCOL.md` with its capture cited.

### 7.3 Known-good baselines (do not regress)

| check | expected |
|---|---|
| every test binary | the counts in `CLAUDE.md` "Definition of done" (enforced by `tools/check.sh`) |
| `chromawave_replay captures/029_cold_confirm.jsonl --device lumi` | 112 messages → 112 events |
| `chromawave_replay captures/002_slide_glide.jsonl --device lumi` | **578** events, **562** of them carrying `press=` (16 notes + 562 channel-pressure messages) |
| `chromawave_replay captures/034_orchid_bidir.jsonl --device orchid` | 18 events, 6 note-offs (`off`), every one `id >= 0` and none with `lift` (ADR 005) |

---

## 8. Work packages (parallelisable)

Each package has one owner, owns a disjoint set of paths, and has a machine-checkable
"done". Packages marked **[HW]** need a human and a physical device; do not start
them autonomously.

| id | package | owns | depends on | done when |
|---|---|---|---|---|
| WP-1 | **Profile registry** — profiles as data, match by VID/PID/name, unit tests | `core/include/chromawave/profile.hpp`, `core/include/chromawave/json.hpp`, `core/third_party/jsmn/`, `core/profiles/`, `core/tests/test_profile.cpp`, `core/tests/test_json.cpp` | core interfaces | three profiles load, match, and drive `InputAdapter`/`Arming`; tests pass. **Partly met:** LUMI, Orchid and generic-fallback profiles load, match and drive `InputAdapter`/`Arming`. `generic-midi.json` (`"fallback": true`) is returned by `Registry::match` only when no VID/PID or name matches. Every profile declares all eight capabilities, `config` included. `test_profile` (195 checks) reproduces the 029/002/034 baselines, plus generic replays of 034/035/002/005; `chromawave_replay` loads profiles from JSON. `json.hpp` parses numbers with fast_float and builds for macOS 11 (`test_json`, 82 checks). The S49 profile waits on WP-6 captures |
| WP-2 | **LUMI LED decode [HW]** — decode `0x30`/`0x50`/`10 02` frames from existing captures; only then attempt a write | `docs/LED-PROTOCOL.md`, `tools/led_*.py` | captures 002/006/008 | frame structure documented with evidence; no writes until documented |
| WP-3 | **Config write [HW]** — resolve `0x76` addressing; one checkbox toggle in a different mode per experiment | `docs/CONFIG-PROTOCOL.md`, `tools/config_*.py` | human at device | a setting is changed from our code and verified by the device's own UI |
| WP-4 | **App shell** — standalone app + DAW plugin (VST3, CLAP, AU) consuming `chromawave_core` and the WP-11 engine only. Framework must keep shipped binaries MIT-compatible. Decided in [ADR 003](adr/003-plugin-framework.md) (accepted 2026-11-27): CLAP-native plugin wrapped to VST3 / AU / standalone by clap-wrapper (all MIT / Apache-2.0), iPlug2 as fallback. GUI proposed in [ADR 004](adr/004-gui.md): web UI in an embedded WebView (choc) behind a JSON message bridge, Visage as fallback | `app/`, `app/ui/`, `app/CMakeLists.txt`, `docs/adr/` (framework + GUI ADRs) | WP-1, WP-11 | ADRs 003 and 004 accepted (spike gates passed); plugin validators pass for each format shipped (e.g. `auval` for AU); plays MPE from LUMI; no core modifications. **Spike done (2026-11-27); ADR 003 accepted, ADR 004 proposed:** `app/` builds a CLAP instrument on core + engine, wrapped to VST3 / AUv2 / standalone by clap-wrapper v0.18.0, with a choc WebView GUI, targeting macOS 11.0. `clap-validator` 0.4.1: 35 passed, 0 failed, 9 skipped (optional features); VST3 `validator` 47/47 (extensive 537/537); `auval` passes; capture 002/005 replays deliver every pressure and tuning value with stable note ids in CLAP, VST3 and AU paths. Open: ADR 004 rows 2 (WebView2 runtime terms, Windows test), 3 and 5 (DAWs, VoiceOver: human), plays MPE from LUMI [HW] |
| WP-5 | **MPE output validation** — drive a third-party MPE synth (Surge XT) from captures, verify pressure/bend | `app/`, `docs/MPE-VALIDATION.md` | WP-4 | pressure and bend audibly/measurably correct; report with evidence |
| WP-6 | **S49 profile [HW]** — capture + profile + poly-AT→MPE test | `docs/devices/kontrol-s49.md`, `captures/s49_*` | hardware | profile written; `A0` pressure drives MPE output |
| WP-7 | **Orchid completion [HW]** — bass/drums/chord-button captures | `docs/devices/orchid.md`, `captures/orchid_*` | hardware | four channels captured; clock-stall retested |
| WP-8 | **Harmony engine** — chords/arp/scale, host-side, bypassable, no hardware | `core/include/chromawave/harmony.hpp`, `core/tests/test_harmony.cpp`, `docs/HARMONY.md` | core | deterministic unit tests; documented interaction with on-device harmony. **Met:** 143 checks incl. captures 005 and 034; on-device interaction in HARMONY.md §1.5 |
| WP-9 | **CI + corpus harness** — run tests and replay counts on every change | `.github/workflows/ci.yml`, `tools/check.sh` | WP-1 | CI green; baseline counts enforced. **Met:** `tools/check.sh` builds core + engine, runs every test binary and enforces every CLAUDE.md baseline (exact check counts, the 029/002/034 replay counts); it passes on macOS (Apple clang) and Ubuntu 24.04 (GCC 13, run locally in Docker) and fails on a mutated baseline or on dropped pressure handling. CI green on GitHub (run 46097460964: macos-latest and ubuntu-24.04) |
| WP-10 | **Preservation + release readiness** — firmware/config reality, what ships, what must not | `docs/RELEASE-READINESS.md` | — | checklist with evidence status per item. **Met:** `docs/RELEASE-READINESS.md` records status and evidence for what ships, licences, must-not-ship, device writes, device support, naming and release-blocking questions. Licences and vendor exclusion are met (git history verified). Not met for release: no packaged release (WP-4 spike only), S49 and second-unit captures missing. Fixes for other owners are listed in its §8 |
| WP-11 | **Sound engine** — MIT, expression-first; one voice core for sample and oscillator sources; SFZ import bridge for a documented opcode subset (ADR 002). No hardware, no plugin framework | `engine/`, `engine/tests/`, `docs/SFZ-SUPPORT.md`, `THIRD_PARTY_NOTICES` | core interfaces | (1) SFZ parser + subset translation pass unit tests on the CC0 libraries named in ADR 001, and skipped opcodes are reported; (2) replaying captures through the engine shows per-voice filter following the recorded pressure (`002_slide_glide.jsonl`) and per-voice pitch following the recorded glide (`005_studio_mode_bend_long.jsonl`; 002 contains no bend, glide was gated off: PROTOCOL.md), offline render, asserted numerically — **met** by `test_voices`; (3) oscillator source plays through the same voice core — **met** by `test_osc` (SFZ built-in generators: sine, PolyBLEP saw and square, PolyBLAMP triangle, white noise; pitch measured against equal temperament and the bend recorded in 005, cutoff against the pressure in 002); (4) no allocation or locking on the audio thread, checked by test — allocation **checked** by `test_voices` (counting `operator new`); locking is absent by construction (no mutex in `engine.hpp`). Disk streaming is a later milestone |
| WP-12 | **Character** — distinctive oscillator behaviour on top of the clean WP-11 source, our own design (not a model of any named instrument): start phase, drift, pulse width, unison, waveform shape, hard sync, drive, wavetables. Amount 0 always reproduces the clean oscillator. Plan and build order: [CHARACTER.md](CHARACTER.md) | `docs/CHARACTER.md`, engine oscillator code and tests (shared with WP-11: one writer at a time) | WP-11 | each feature: amount 0 bit-identical to clean, effect measured numerically, deterministic, no allocation, aliasing checked where harmonics are added; preset fields documented in PRESET-FORMAT with a tested example **Met (2026-11-27):** all eight features (start phase, drift, pulse width, unison, shape, hard sync, drive, built-in wavetables) in `engine/include/chromawave/engine/character.hpp` + `engine.hpp`, preset `character` block and seven `osc.*` expression targets; amount 0 bit-identical to the WP-11 oscillator (`test_osc` unchanged); each effect measured, seeded, no allocation, aliasing compared with naive versions; `test_character` (107 checks) incl. a 002 capture replay; contract in CHARACTER.md, preset fields in PRESET-FORMAT §5/§10. Open: user wavetable files (needs a format) |

### 8.1 Swarm protocol

* **One owner per path set.** If you need a file outside your set, request it; do not
  edit it. The table above is the ownership map.
* **Interfaces are frozen.** `canonical.hpp`, `input.hpp`, `router.hpp`, `sysex.hpp`,
  `arming.hpp` are contract. Extend by adding new headers, not by changing these
  unless you write an ADR.
* **Report format** (append to your package's doc, keep it short):
  `What changed · Files · Tests run and result · Captures added · Open questions ·
  Confidence (with the evidence for it)`.
* **Blocked on a human?** Say so explicitly and stop. Do not simulate hardware
  behaviour in tests to make progress.
* **Conflicts:** if two packages disagree about a protocol fact, the capture wins and
  the disagreement goes into `docs/OPEN-QUESTIONS.md`.

---

## 9. Open questions (do not guess these)

| # | question | blocks | how to resolve |
|---|---|---|---|
| 1 | `0x76` config addressing and value packing | WP-3, bend/pressure parity | one toggle per mode, diff the SysEx |
| 2 | LED frame semantics (`0x30`, `0x50`, `10 02`) | WP-2 | decode captured frames, then a controlled write |
| 3 | Does the LUMI behave the same on other firmware/units? | release | WP-6-style capture on a second unit |
| 4 | BLE MIDI on the LUMI: does it need arming? | transport choice | pair and capture |
| 5 | S49: MIDI mode requirement, NI agent contention, release velocity, Light Guide writability | WP-6 | capture on arrival |
| 6 | Orchid: clock-stall reproducibility; ch2/ch4 content | WP-7 | controlled retest |
| 7 | Can capabilities be auto-discovered instead of profiled? | scaling | start with profiles; revisit after three devices |

---

## 10. Tools reference

```
.venv/bin/python tools/lumi_capture.py --list
.venv/bin/python tools/lumi_capture.py --port LUMI --out captures/x.jsonl --seconds 15
.venv/bin/python tools/lumi_analyze.py captures/x.jsonl
.venv/bin/python tools/lumi_arm.py --mode end-only --seconds 15
.venv/bin/python tools/lumi_send.py --command endAPIMode
.venv/bin/python tools/blocks_server.py decode captures/hub_12910_raw.bin
.venv/bin/python tools/usbwatch.py --seconds 60
```

Core:

```
cd core && cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
ctest --test-dir build --output-on-failure
./build/chromawave_replay ../captures/029_cold_confirm.jsonl --device lumi
```

---

## 11. Glossary

* **MPE** — MIDI Polyphonic Expression: one note per channel, channel pressure and
  per-note bend.
* **Poly AT** — polyphonic aftertouch (`A0`): per-note pressure on a single channel.
* **Arming** — bringing a dormant device into a state where it emits MIDI.
* **Part / zone** — an independent channel group (MPE zone, Orchid treble/bass/drums).
* **Canonical event** — `NoteEvent`, the device-independent representation.
* **Capture** — a timestamped JSONL recording of raw MIDI/SysEx bytes; the only
  admissible evidence for a protocol claim.
