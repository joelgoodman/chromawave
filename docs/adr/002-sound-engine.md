# ADR 002 — our own expression-first sound engine, with an SFZ import bridge

Date: 2026-11-26
Status: proposed

## Context

ADR 001 set SFZ as the sound layer and assumed an embedded SFZ engine (sfizz). Its
verification log (2026-11-26) found:

* upstream `sfztools/sfizz` was archived on 2026-06-21 and is unmaintained;
* upstream sfizz has no MPE / per-note expression support (feature request #1313 never
  merged); an MPE fork (`rullopat/sfizioso`) exists but is unverified;
* the project is MIT, so Surge XT (GPL-3.0) cannot provide synthesis, and a synth
  engine has to be written or assembled from permissive parts anyway.

Per-note expression (strike, press, glide, slide, lift — `docs/EXPRESSION-MODEL.md`)
is the product's core feature. An engine that receives it only as MIDI channel
messages, and was not designed for it, is the wrong foundation.

On licensing, three different things are often conflated:

1. **The SFZ format** is an open, publicly documented text format. Reading or writing
   it imposes no licence terms on the app.
2. **SFZ engines' code** (sfizz: BSD-2-Clause) only binds us if we copy or link it.
   BSD-2 is MIT-compatible; it requires keeping its copyright notice.
3. **SFZ instrument content** (samples + `.sfz` files) carries its own licence
   (CC0, CC-BY, CC-BY-NC, …). That licence governs *redistribution of the content*,
   not the app that loads a file the user already has.

So supporting SFZ does not force any licence on the app. The obligations arise only if
we copy engine code (keep notices) or bundle/redistribute instruments (honour their
licence).

## Decision

1. **Build our own sound engine** in this repository, MIT-licensed, as a new module
   beside the core (no changes to frozen `core/include/chromawave/*.hpp`).
2. **One voice architecture for samples and synthesis.** Every voice receives the
   canonical per-note dimensions directly from `NoteEvent`; sample playback and
   oscillator synthesis are two voice *sources* sharing envelopes, filters and the
   modulation layer that preset `expression` mappings target (ADR 001).
3. **SFZ is supported through an import bridge, not an embedded engine.** A loader
   parses `.sfz` files and translates a **documented subset** of opcodes into the
   engine's own instrument model. The engine never depends on SFZ internally; other
   formats could get their own bridge later.
4. **Unsupported opcodes are reported, never silently ignored.** On load, the bridge
   lists opcodes it skipped, so users and preset authors know an instrument may not
   sound as intended in our app.
5. **No sfizz code initially.** sfizz may be read as a reference. If any of its code is
   later copied, it is kept in a clearly marked directory with its BSD-2-Clause notice,
   and recorded in a `THIRD_PARTY_NOTICES` file.
6. **Content licences are surfaced, not inherited.** The app shows an instrument's
   licence where known; anything we bundle or host must be CC0, public domain, CC-BY
   or CC-BY-SA with attribution. Non-commercial (`-NC`) and custom licences are never
   bundled.
7. **Permissive building blocks only**, e.g. dr_libs (MIT-0) / stb_vorbis (public
   domain) for decoding. Each dependency's licence is checked at source before adding
   it (CLAUDE.md licence rule).

### Initial SFZ subset (target; refined in [`docs/SFZ-SUPPORT.md`](../SFZ-SUPPORT.md))

Chosen to cover the CC0 libraries named in ADR 001's verification log:

* structure: `<region>`, `<group>`, `<global>`, `<control>` (`default_path`), `#define`
  and `#include`;
* mapping: `sample`, `lokey`/`hikey`/`key`, `lovel`/`hivel`, `pitch_keycenter`,
  `tune`, `transpose`, `seq_length`/`seq_position` (round robin), `trigger=release`;
* playback: `offset`, `end`, `loop_mode`, `loop_start`, `loop_end`, `volume`, `pan`,
  `amp_veltrack`;
* envelope: `ampeg_attack`, `ampeg_decay`, `ampeg_sustain`, `ampeg_release`;
* filter: `fil_type` (basic low/high/band-pass), `cutoff`, `resonance`.

Keyswitches, CC-driven opcodes, modulation curves and ARIA extensions are deferred.

### Build order

1. SFZ parser + subset translation, with unit tests on real files (no audio).
2. In-memory sample voices; per-note pitch and pressure from `NoteEvent`.
3. Capture acceptance test: replay `captures/002_slide_glide.jsonl` (pressure) and
   `captures/005_studio_mode_bend_long.jsonl` (glide; 002 has no bend) through the engine
   and assert per-voice pitch and filter follow the recorded glide and pressure.
4. Oscillator voice source on the same voice core.
5. Disk streaming, when library sizes require it.

## Consequences

* Real-time engineering is ours: disk streaming, resampling quality, voice stealing,
  no allocation or blocking on the audio thread. This is the main cost and risk.
* "Plays SFZ" means "plays the documented subset"; the support doc and load-time
  report must make that explicit.
* ADR 001's preset format is unaffected: `sound.sfz` now means "imported through the
  bridge"; a later `sound` kind for synth patches uses the same `expression` and
  `harmony` blocks.
* New work package needed for the engine (owner, paths, done-criteria), to be added to
  `docs/SPEC.md` §8. WP-4 hosts it; WP-8 (harmony) feeds it `NoteEvent`s.

## Alternatives considered

* **Embed upstream sfizz.** Rejected: archived and unmaintained; no per-note expression.
* **Adopt the sfizioso fork.** Rejected as a foundation: single-maintainer, unverified,
  and still MIDI-channel-based rather than expression-first. Kept as a reference.
* **Vendor sfizz and maintain it ourselves.** Rejected: large unfamiliar codebase to
  own, still built around MIDI rather than canonical events.
* **Separate engines for samples and synthesis.** Rejected: duplicates voice
  management and gives presets two different parameter vocabularies.
