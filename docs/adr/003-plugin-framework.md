# ADR 003 — app shell framework: CLAP-native plugin, wrapped to VST3 / AU / standalone

Date: 2026-11-27
Status: accepted (2026-11-27). Every row of the acceptance gate passes: rows 1–5 and 7 pass, row 6 is recorded (see "Spike results")

## Context

WP-4 (`docs/SPEC.md` §8) is the app shell: a standalone app plus a DAW plugin in VST3,
CLAP and AU. It consumes `chromawave_core` and the WP-11 engine (ADR 002) and must not
modify either. SPEC requires the framework to be chosen by ADR, with licences checked at
source, before any code is written.

Constraints:

1. **MIT project** (`LICENSE`). No GPL/AGPL code in shipped binaries (CLAUDE.md).
2. **Formats:** VST3, CLAP, AU (macOS; `auval` must pass), plus a standalone app.
3. **Per-note expression is the product's core feature** (`docs/EXPRESSION-MODEL.md`,
   ADR 002). The shell should pass strike / press / glide / slide / lift per note with
   as little MIDI round-tripping as possible.
4. **We already own the DSP** (ADR 002) and the MIDI → canonical layer (`chromawave_core`).
   The framework needs to supply plugin glue, a host-facing event model, a standalone
   host, and a GUI. It does not need to supply DSP.

ADR 001's verification log (claim 4) relied on secondary sources. This ADR re-checks
licences at source.

### Licence and format check (2026-11-27, licence files and READMEs read at source)

| component | licence (from its LICENSE file) | formats (from its README) | redistribution conditions |
|---|---|---|---|
| CLAP SDK (`free-audio/clap`) | MIT | — (it *is* the CLAP format) | keep notice |
| clap-wrapper (`free-audio/clap-wrapper`) | MIT | wraps a CLAP plugin as VST3, AUv2, AUv3, AAX, simple standalone | keep notice; README: AAX is GPL-3 or Avid licence, Windows ASIO is GPL-3 or Steinberg licence |
| VST3 SDK (`steinbergmedia/vst3sdk`) | MIT (LICENSE.txt at v3.8.0_build_66 and on master 3cdf9ca, read 2026-11-27) | — | keep notice; VST name/logo optional, Steinberg guidelines apply if used (SDK README, quoted under gate row 7) |
| AudioUnitSDK (`apple/AudioUnitSDK`) | Apache-2.0 | — | ship licence copy; no NOTICE file exists (checked at 1.1.0 and master, gate row 7) |
| iPlug2 | zlib-like ("iPlug 2 C++ Plug-in Framework" notice) | CLAP, VST2, VST3, AUv2, AUv3, AAX, WAM, standalone | don't misrepresent origin; mark altered source; bundled deps (WDL, NanoVG, RtAudio, RtMidi…) each keep their own notice |
| DPF | ISC | LADSPA, DSSI, LV2, VST2, VST3, CLAP, JACK/standalone. **No AU** | DPF must be credited; LADSPA/DSSI headers are LGPL |
| JUCE 8 | AGPLv3 or JUCE licence (ADR 001 log; not re-read) | all | AGPL incompatible with MIT binaries; JUCE licence binds every redistributor |

None of the READMEs mentions MPE or per-note expression handling, so expression support
in every option is **unverified** and goes into the acceptance gate.

## Decision

1. **The plugin is written against the CLAP API directly** (MIT). CLAP is our one
   in-process plugin interface. There is no framework abstraction layer of our own on top of it.
2. **VST3, AU (v2) and the standalone app are produced by clap-wrapper** (MIT), using
   the VST3 SDK (MIT) and AudioUnitSDK (Apache-2.0). AAX is out of scope. On Windows the
   standalone is built **without ASIO** (`RTAUDIO_API_ASIO=OFF`), because ASIO would
   bring in GPL-3 or Steinberg licence terms.
3. **Hypothesis this rests on (to verify in the gate):** CLAP carries per-note
   expression natively (note IDs plus per-note pressure, tuning and brightness
   expression events), so `NoteEvent` dimensions map onto CLAP note expressions without
   collapsing to channel MIDI. If that holds, CLAP is the most direct match for our
   expression model of the available host APIs.
4. **Layering:** `app/` contains a thin CLAP adapter. It translates host events to
   `NoteEvent`, drives the WP-11 engine, and owns transport (ports, timestamps). The
   adapter, the core and the engine stay framework-free, so if this ADR is ever reversed
   only the adapter changes.
5. **GUI library is a separate decision:** [ADR 004](004-gui.md) (proposed: web UI in an embedded WebView). CLAP and clap-wrapper ship no
   GUI. Candidates must be MIT-compatible and checked at source like the table above.
   Until then the plugin exposes parameters to the host's generic editor.
6. **Notices:** every component in the table that we ship is listed with its licence
   text in `THIRD_PARTY_NOTICES` (created by WP-11; WP-4 appends to it).

This ADR changes no frozen header in `core/include/chromawave/`.

### Acceptance gate (spike, before status → accepted)

A minimal CLAP instrument (sine voice, no GUI) built with clap-wrapper must:

| # | check | evidence required |
|---|---|---|
| 1 | load and pass `clap-validator` | validator output |
| 2 | VST3 build passes Steinberg's `validator` | validator output |
| 3 | AUv2 build passes `auval` | `auval` output |
| 4 | standalone opens CoreMIDI ports and plays, no ASIO in the build | build config + run log |
| 5 | CLAP build receives per-note pressure and per-note tuning, with stable note IDs, when replaying `captures/002_slide_glide.jsonl` through a host or test harness | log of per-note values vs capture |
| 6 | VST3 and AU builds: record what reaches the plugin for the same replay (note expression, MPE channel messages, or nothing) | log per format |
| 7 | the VST trademark/logo condition and the AudioUnitSDK NOTICE question are resolved | source quoted in this ADR |

Row 6 does not need to pass. It records how each wrapped format degrades, and the
result goes into the capability docs. Any failure in rows 1–5 or 7 sends the decision
back to review, with iPlug2 as the fallback (below).

## Spike results (2026-11-27)

Built on macOS 27.2.1 (arm64), Apple clang 21.0.0, CMake 4.5.0, Ninja, Xcode 27.2. Code in
`app/` (`app/CMakeLists.txt`). Dependencies are fetched by `app/cmake/dependencies.cmake`,
pinned by commit: CLAP 1.2.10 (`195b42a`), clap-wrapper v0.18.0 (`c3a2531`), VST3 SDK
v3.8.0_build_66 (`9fad977`), AudioUnitSDK 1.1.0 (`53a9a20`), choc (`8af031c`). The SDK
versions are the ones clap-wrapper v0.18.0 pins itself.

The plugin (`app/src/plugin.cpp`) is a CLAP instrument. Its sound is the engine's
oscillator source (`<region> sample=*saw cutoff=900 ampeg_release=0.25`, press → filter
cutoff +3 octaves). It is a saw rather than the sine the gate names, so pressure is
audible; the gate is about plumbing, not timbre. Extensions: audio-ports, note-ports,
params (one: Volume), state, gui (ADR 004), clap-wrapper's `clap.plugin-info-as-vst3`.
It accepts CLAP note events and expressions (`app/src/clap_notes.hpp`, a fresh canonical
id per note-on) and raw MIDI / MPE (the core's `InputAdapter`, MPE lower zone, bend
range 48 as measured for LUMI in `docs/PROTOCOL.md` §3a). It prefers the CLAP dialect,
except as AUv2 or standalone, where it asks for raw MIDI (reason under row 6). Formats
produced: `Chromawave Spike.clap`, `.vst3`, `.component`, `.app`. No core or engine
file was changed.

Build and run (needs network on first configure; not part of `tools/check.sh`):

```bash
cmake -S app -B app/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build app/build -j
ctest --test-dir app/build --output-on-failure                       # test_bridge
P=app/build/plugins
app/build/clap_replay "$P/Chromawave Spike.clap" captures/002_slide_glide.jsonl --mode clap
clap-validator validate "$P/Chromawave Spike.clap"                    # row 1; build of clap-validator below
cmake --build app/build --target vst3_validator                       # builds Steinberg's validator
app/build/validator-build/bin/Debug/validator -e "$P/Chromawave Spike.vst3"
cp -R "$P/Chromawave Spike.component" ~/Library/Audio/Plug-Ins/Components/ && auval -v aumu CwSp Chrw
app/tools/standalone_gate.sh                                          # plays through the default output
```

| # | result | evidence |
|---|---|---|
| 1 | **pass** | `clap-validator` 0.4.1 (tag `0.4.1`, commit `152b982`, the latest release; MIT, `LICENSE` and `Cargo.toml` read at that commit; a dev tool, not shipped), built with Homebrew's Rust (cargo 1.100.0) by `cargo install --git https://github.com/free-audio/clap-validator --tag 0.4.1 --root <dir outside the repo>`. `clap-validator validate "app/build/plugins/Chromawave Spike.clap"` runs all 44 tests it has (`clap-validator list tests`). First run: "44 tests run, 32 passed, 3 failed, 0 warnings, 9 skipped". The three failures were `state-reproducibility-basic`, `-binary` and `-buffered`: "After reloading the state, these parameter values changed without a rescan request" (Volume). Cause: `stLoad` in `app/src/plugin.cpp` set the volume without telling the host; CLAP `ext/params.h` ("Loading a preset") says to call `clap_host_params.rescan()` if anything changed. Fix: `stLoad` now calls `rescan(CLAP_PARAM_RESCAN_VALUES)`. After the fix: "44 tests run, 35 passed, 0 failed, 0 warnings, 9 skipped", exit code 0. Skipped, each because the plugin lacks an optional feature: `preset-discovery-crawl`, `-descriptor-consistency`, `-load` (no `clap.preset-discovery-factory/2`); `process-audio-double-out-of-place`, `-in-place` (no 64-bit audio); `process-audio-denormals` (no audio input ports, it is an instrument); `layout-audio-ports-activation`, `layout-audio-ports-config`, `layout-configurable-audio-ports` (those extensions are not implemented). clap-validator has no GUI tests. Re-checked after the fix, unchanged: `test_bridge`; `clap_replay` 002 / 005 in both modes (row 5 counts); VST3 `validator` 47/47 and `-e` 537/537; `vst3_replay` 002 / 005 in both modes; `auval` "AU VALIDATION SUCCEEDED" (installed for the run, removed after) and `au_replay` 002 / 005; `app/tools/standalone_gate.sh` (578 MIDI in, 8 on, 562 pressure, 8 off, peak 0.524); `tools/check.sh` |
| 2 | **pass** | Steinberg `validator` built from the pinned SDK (clap-wrapper's `vst3_validator` target): default run "Result: 47 tests passed, 0 tests failed"; extensive run (`-e`) "Result: 537 tests passed, 0 tests failed" |
| 3 | **pass** | `auval -v aumu CwSp Chrw` (AU Validation Tool 1.10.0): "AU VALIDATION SUCCEEDED", no FAIL or WARNING lines. The component was installed to `~/Library/Audio/Plug-Ins/Components` for the run and removed afterwards |
| 4 | **pass** | Build config: clap-wrapper's macOS standalone uses CoreAudio/CoreMIDI, not RtAudio (`cmake/wrap_standalone.cmake`, `CLAP_WRAPPER_STANDALONE_RTAUDIO` OFF); `RTAUDIO_API_ASIO` is forced OFF; the binary links CoreAudio and CoreMIDI (`otool -L`) and contains no "asio" string. Run (`app/tools/standalone_gate.sh`): a virtual CoreMIDI source played capture 002 into the app, which binds every MIDI input by default; the plugin log shows flavor `standalone`, 578/578 MIDI messages received, 8 note-ons, 562 pressure updates, 8 note-offs to the engine, and output peak 0.524 from the app's audio callback. Not checked by ear |
| 5 | **pass** | `clap_replay --mode clap`. Capture 002: host sent 8 note-on, 8 note-off, 562 pressure (D0/127), all 578 received with their host note_id and value; engine got 8 distinct canonical ids, each pressure on the right id. Capture 002 contains no pitch bend (`docs/PROTOCOL.md` §3), so tuning was checked on capture 005: 64 tuning expressions (bend through range 48) and 627 pressure, all received with note_id and value, 35 distinct ids for 35 note-ons; 17 bends that arrive after their channel's note-off target no note and are not sent. Audio rendered, peak 0.524 (002) / 0.092 (005). `--mode midi` (raw MIDI into the same .clap) gives 578 → 8 on / 8 off / 562 pressure, matching the core's `chromawave_replay` baseline |
| 6 | recorded | see below |
| 7 | **pass** | quoted below |

**Row 6, what reaches the plugin per format** (same captures, plugin event log):

* **CLAP:** per-note pressure and tuning as `CLAP_EVENT_NOTE_EXPRESSION` with stable
  note ids (row 5).
* **AUv2** (`app/tools/au_replay.cpp`, `MusicDeviceMIDIEvent` with the raw bytes, as an AU
  host delivers live MIDI): with the plugin preferring raw MIDI, every message arrives
  unchanged as `CLAP_EVENT_MIDI` (002: 578 = 8×80, 8×90, 562×D0; 005: 779 including
  81×E0). The core's adapter then gives the same events as the MIDI replay (005: 627
  pressure, 64 bend). If the plugin preferred the CLAP dialect, clap-wrapper would turn
  channel pressure into a channel-wide pressure expression and **pitch bend into a
  tuning expression with a fixed ±2 semitone range** (`src/detail/auv2/process.cpp`,
  case 0xE). That is wrong for MPE's per-note bend (48 on LUMI), which is why the plugin
  asks for MIDI when wrapped as AUv2.
* **VST3** (`app/tools/vst3_replay.cpp`, VST3 SDK hosting classes). VST3 has no raw MIDI,
  so two host behaviours were emulated; which one a given DAW uses is unverified.
  *Note-expression host:* note-on/off with note ids, pressure as `kPolyPressureEvent`,
  bend as `kTuningTypeID`. These arrive as CLAP note events plus PRESSURE / TUNING note
  expressions with the host's note ids (002: 562 pressure; 005: 627 pressure, 64 tuning).
  *Plain-MIDI host:* note-on/off without ids, pressure and bend as changes to the plugin's
  `IMidiMapping` parameters. Notes arrive as CLAP note events, but pressure and bend
  arrive as `CLAP_EVENT_MIDI` D0/E0 (002: 562 D0; 005: 627 D0, 81 E0). The core's
  adapter never saw those notes, so the plugin routes such MIDI to the CLAP notes held
  on that channel (`plugin.cpp`, "Mixed delivery"); with that, the engine gets 562 / 627
  pressure and 64 bend. This routing was written from reading clap-wrapper's source
  before the run. A run without it was not made. From the same source,
  clap-wrapper keeps only the **last** point of each MIDI-mapped parameter per block
  (`src/detail/vst3/process.cpp`, `getPoint(nums - 1, ...)`), so faster controllers lose
  intermediate values on this path. At LUMI's ~20 messages/s with 256-frame blocks no
  loss showed in these captures.

**Row 7, quoted at source:**

* VST3 SDK `README.md` (v3.8.0_build_66 and master, "Trademark and Logo Usage"):
  "Trademark usage (e.g. "VST" name or logo) is optional under MIT license, but if used,
  must comply with Steinberg's official trademark rules." Prohibited: "Using “VST” (or
  derivatives like “VSTi”) in company or product names." We use neither the logo nor
  the name. Note: the v3.8.0_build_66 README still says, in its package list, that a
  "Steinberg VST 3 Plug-In SDK Licensing Agreement" must be signed; the same README's
  licence section says the GPLv3 and proprietary licences "no longer available", and
  master no longer has that package-list line. `LICENSE.txt` is MIT in both.
* AudioUnitSDK: no `NOTICE` file at tag 1.1.0 or on master (repository listing,
  2026-11-27), so Apache-2.0 §4(d) adds no obligation; §4(a), shipping the licence text,
  stays.

**Findings for other packages:**

* The core's `chromawave/json.hpp` uses `std::from_chars` for `double`, which Apple's
  libc++ marks "introduced in macOS 26.0". Any target including it (the bridge does) has
  a macOS 26 deployment floor; `app/` sets `CMAKE_OSX_DEPLOYMENT_TARGET` 26.0. A plugin
  should run on older macOS; that needs a core change (WP-1), not an app workaround.
  **Resolved 2026-11-27:** `json.hpp` now uses fast_float (`core/third_party/fast_float`,
  `test_json_oldest_macos` builds it at 11.0) and `app/` targets macOS 11.0. Rebuilt at
  11.0: every bundle's `LC_BUILD_VERSION` minos is 11.0, the VST3 `validator` passes
  47/47, `auval` succeeds and `clap_replay` on 002 passes.
* Gate row 5 names capture 002, which has no pitch bend; tuning can only be checked on
  005. The row is kept as written and the 005 run is recorded above.
* The MIDI-path bend range (48) is a fixed spike value. Choosing it per connected
  controller (profile) is WP-4 follow-up work.

Row 1 was run on 2026-11-27 (above), so every gate row is met and the ADR is **accepted**. Row 1's first-run failures were a
bug in our plugin's state code, not in CLAP or clap-wrapper, so they did not send the
decision back to review. The hypothesis in Decision 3 held for CLAP (row 5).

## Consequences

* **Fully permissive stack.** Every shipped component is MIT, Apache-2.0 or similar.
  Forks and redistributors need no extra licence, which suits a community instrument.
* **We build more ourselves than with an all-in-one framework:** GUI, preset browser,
  and the standalone's settings UI. In exchange there is no framework lock-in: the
  adapter is small and the engine is ours (ADR 002).
* **Format behaviour differs.** Hosts that load VST3 or AU may deliver expression as
  MPE channel messages rather than per-note events. `chromawave_core`'s input path
  already handles MPE-style MIDI, so the adapter falls back to it. Gate row 6 says
  where this applies.
* **AAX (Pro Tools) is not supported** without Avid's SDK terms. Revisit only on demand.
* **WP-4** in `docs/SPEC.md` points at this ADR. The GUI ADR ([004](004-gui.md)) is a WP-4
  prerequisite for any UI work.
* **WP-5** (MPE output validation) is unaffected: it tests the core's MIDI output, not
  the plugin format.

## Alternatives considered

* **iPlug2** (zlib-like). Covers every format we need, including standalone and AUv3,
  and ships a GUI layer. It is the **fallback** if the gate fails. Not chosen first:
  its README does not mention per-note expression. It also carries more bundled code
  (WDL, NanoVG, …) with notices to track, and its event model is MIDI-centred rather than
  CLAP's per-note model. If the GUI decision turns out costly, iPlug2's built-in GUI could
  justify revisiting.
* **DPF** (ISC). Rejected: it has no AU target, and AU is required (SPEC WP-4).
* **VST3 SDK + CLAP SDK + AudioUnitSDK, each implemented by hand.** Rejected: this
  writes three format adapters and duplicates what clap-wrapper already does under MIT.
* **JUCE 8.** Rejected: the AGPLv3 option is incompatible with MIT binaries. The JUCE
  licence option makes every redistributor and fork take a JUCE licence (Starter tier
  capped by revenue), which conflicts with an open community instrument.
