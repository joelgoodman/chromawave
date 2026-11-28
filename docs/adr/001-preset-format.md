# ADR 001 — open preset format: SFZ sounds + JSON performance layer

Date: 2026-11-26
Status: proposed

## Context

The product is an open-source, community-sourced instrument: a standalone app and DAW
plugin that works with any MIDI controller, offers performance features (auto-chords,
arpeggios, scales) and lets users author and share their own presets. It is an
alternative to ROLI Studio Player, not a reimplementation of it; ROLI presets and
content are never loaded or copied (SPEC §2 rule 5).

Presets must therefore be:

1. **Open and documented** — authorable without our app, reviewable as text.
2. **Portable** — usable outside this project where a standard already exists.
3. **Controller-independent** — a preset must play sensibly on a device with fewer
   expression dimensions than the one it was made on (`docs/EXPRESSION-MODEL.md`:
   dimensions are native / emulated / absent).
4. **Licensable** — community sharing needs explicit per-preset licence terms.

No existing standard covers expression mapping across heterogeneous controllers plus
chord/arp performance settings. Sampled-instrument definition, by contrast, has a de
facto open standard (SFZ).

This ADR does not change any frozen header in `core/include/chromawave/`. It defines a new
data format and, when implemented, new headers/modules alongside the core.

## Decision

A preset is two layers, kept in separate files.

### Layer 1 — sound: SFZ

Sampled instruments are plain SFZ files plus their samples. We embed an SFZ engine
(candidate: **sfizz**) rather than define our own sample format. Any SFZ file is a
valid sound; our sounds are valid in other SFZ players, minus our performance layer.

### Layer 2 — performance: `*.preset.json`

A small, versioned JSON document that references a sound and describes everything
SFZ does not:

> **Note (2026-11-27):** this example is kept as originally proposed. It is superseded
> by [`docs/PRESET-FORMAT.md`](../PRESET-FORMAT.md): the format id is now
> `"format": "chromawave-preset"` (the project is not ROLI's, and the core library was
> renamed), and the curve, glide and release fields changed too. PRESET-FORMAT §9 lists
> every difference. The reader rejects `"roli-preset"` (`engine/tests/test_preset.cpp`), so
> do not copy this example.

```json
{
  "format": "roli-preset",
  "version": 1,
  "meta": {
    "name": "Glass Pad Chords",
    "author": "example",
    "license": "CC-BY-4.0",
    "tags": ["pad", "chords"],
    "description": "Pressure opens the filter; glide bends per note."
  },
  "sound": { "sfz": "sounds/glass-pad/glass-pad.sfz" },
  "expression": {
    "strike": { "target": "amp.velocity", "curve": "linear" },
    "press":  { "target": "filter.cutoff", "amount": 0.6, "curve": "exp",
                "fallback": "none" },
    "glide":  { "target": "pitch", "range_semitones": 2 },
    "slide":  { "target": "filter.resonance", "amount": 0.3,
                "fallback": "mod_wheel" },
    "lift":   { "target": "release.time", "amount": 0.2, "fallback": "none" }
  },
  "harmony": {
    "scale": { "root": "D", "mode": "dorian", "lock": true },
    "chord": { "enabled": true, "type": "triad", "voicing": "open" },
    "arp":   { "enabled": false }
  }
}
```

Rules:

* **Expression sources are the canonical dimensions** (`strike`, `press`, `glide`,
  `slide`, `lift`), never device-specific MIDI. The core's `InputAdapter` already
  normalises devices to these; presets bind to them.
* **Every non-strike mapping declares a `fallback`** for controllers that lack the
  dimension (`none`, or a named global control such as `mod_wheel`). Absent dimensions
  are never synthesised (SPEC §5.1).
* **Targets are a documented, closed vocabulary** (`amp.*`, `filter.*`, `pitch`,
  `release.*`, …) mapped onto SFZ opcodes/CCs by the engine. The vocabulary is
  specified in [`docs/PRESET-FORMAT.md`](../PRESET-FORMAT.md), which also refines this ADR's
  example (its §9 lists the differences).
* **`version` is mandatory**; readers reject unknown major versions and ignore
  unknown keys within a known version.
* **`meta.license` is mandatory** and must be an SPDX identifier.
* Paths are relative to the preset file; no network references.

A shareable bundle is a directory (or zip) holding one or more `*.preset.json` files
and the SFZ sounds they reference.

## Consequences

* **New work:** a sound-engine package (embed SFZ engine, map targets to it), a preset
  loader/validator with a JSON Schema, and `docs/PRESET-FORMAT.md`. These sit beside
  the core; no frozen interface changes.
* **WP-8 (harmony)** must expose its settings in a form the `harmony` block can
  serialise; its unit tests should round-trip presets.
* **WP-4 (app shell, [ADR 003](003-plugin-framework.md))** hosts the engine and preset browser.
* **Synthesised sounds are wanted** but are not specified here. SFZ covers sample
  playback only, so synthesis needs its own engine and a second `sound` kind, decided
  in a separate ADR. The performance layer is designed so `sound` can gain that kind
  without changing `expression` or `harmony`.
* **Licensing:** the project is **MIT** (`LICENSE`, decided 2026-11-26). Every
  embedded dependency must be compatible with MIT distribution: no GPL/AGPL code in
  shipped binaries. This rules out embedding **Surge XT** (GPL-3.0); synthesis must
  come from our own engine or permissively licensed DSP code. It also constrains the
  plugin framework choice for WP-4 (see unverified claim 4).

### Unverified — resolve before status moves to `accepted`

| # | claim this ADR depends on | how to verify |
|---|---|---|
| 1 | sfizz is BSD-2-Clause licensed (MIT-compatible) and embeddable in a plugin, including its own dependencies | read sfizz repository licence, its bundled dependencies' licences, and build docs |
| 2 | sfizz can receive per-note pitch bend and pressure (MPE-style, one note per channel), or exposes an API that lets us apply them per voice | read sfizz docs/source; build a test that plays `captures/002_slide_glide.jsonl` through it and measure per-voice pitch/filter |
| 3 | Enough free SFZ libraries exist under open licences to seed a community catalogue | survey and list candidates with licences |
| 4 | Which plugin framework fits an MIT project. JUCE's free open-source terms are believed to be AGPLv3 (incompatible with MIT binaries), so JUCE would need its commercial/free-tier licence; permissive alternatives (e.g. iPlug2, DPF, or CLAP/VST3 SDKs directly) need their current licences checked | read each framework's licence page; record findings in WP-4 |

If (2) fails, expression is applied in our own voice layer around the SFZ engine, or
the engine choice is revisited; the preset format itself is unaffected.

### Verification log (2026-11-26, desk research only — no code built or run)

Sources are web pages, package indexes and forum posts, not a reading of each
project's licence file or source. Treat each row as "evidence found", not "proven".

| # | finding | status |
|---|---|---|
| 1 | sfizz is **BSD-2-Clause** per Arch, FreshPorts, ALT Linux and ecosyste.ms. Bundled deps: libsamplerate (BSD-2), Abseil (Apache-2.0), dr_libs (MIT-0) — all MIT-compatible. **libsndfile (LGPL-2.1)** is an optional backend: avoid it or link it dynamically. **Upstream `sfztools/sfizz` was archived (read-only) on 2026-06-21.** | licence: **supported**. Embeddability: **risk** — upstream is unmaintained |
| 2 | Upstream sfizz has **no MPE support**: feature request sfztools/sfizz#1313 (2025-04) not merged before the archive; poly-AT request #92 (2020) also open. A fork, **`rullopat/sfizioso`** (BSD-2-Clause), says it adds MPE: per-channel pitch/CC/aftertouch routing, configurable master and per-note bend ranges, MPE RPN auto-configuration. Its quality, maintenance and real behaviour are unverified. | **not met upstream**; fork is a candidate, needs the capture test in row 2 above |
| 3 | Openly licensed SFZ libraries exist: VCSL (CC0), Karoryfer Big Rusty Drums / Frankensnare / Bear Sax (CC0), Splendid Grand Piano (public domain), plus CC-BY (DRS Kit, Muldjord Kit) and CC-BY-SA (LivingRoom Upright). Non-commercial or custom licences also circulate (jRhodes3d CC-BY-NC-4.0, Sonatina CC Sampling Plus) and must be excluded or flagged. Aggregator listings disagree in places. | **supported**; per-library licence files still to check before bundling |
| 4 | **JUCE 8**: AGPLv3 or JUCE licence; free **Starter** tier up to **$20k** annual revenue/funding (forum pricing table, not EULA text). An MIT project can use JUCE only via a JUCE licence, and every redistributor/forker would need their own. **VST3 SDK is MIT since 3.8 (2025-10)** per Steinberg's dev portal. **CLAP: MIT** (per DPF's licensing notes; not checked at source). **DPF: ISC**. **iPlug2: zlib-like** per its own site (one mirror says MIT). | **resolved for planning**: permissive stack (iPlug2 or DPF + VST3/CLAP) keeps the whole project MIT; JUCE adds a per-user licence condition |

Consequences of the log:

* sfizz cannot be adopted as a living upstream dependency. **Decided in
  [ADR 002](002-sound-engine.md):** our own expression-first engine, with SFZ read
  through an import bridge for a documented opcode subset.
* WP-4's framework is proposed in [ADR 003](003-plugin-framework.md) (CLAP + clap-wrapper;
  licences re-checked at source there). JUCE is not the default for an MIT project.

## Alternatives considered

* **Our own sound format.** Rejected: duplicates SFZ, fragments the community, and
  makes our presets useless outside the app.
* **Decent Sampler (`.dspreset`).** Popular and XML-based, but the player is not open
  source, so it cannot be embedded in an open-source instrument.
* **SoundFont 2 (`.sf2`).** Open and widely supported, but binary, dated, and with a
  weaker modulation model than SFZ.
* **Single combined file (expression inside SFZ via custom opcodes).** Rejected:
  breaks portability to other SFZ players and mixes two concerns with different
  authors and update cadences.
* **Surge XT as the synth engine, loading its patches.** Rejected: GPL-3.0 cannot be
  embedded in the MIT project, and its patch format ties presets to one engine's
  parameter set. Synthesis goes to a separate ADR.
