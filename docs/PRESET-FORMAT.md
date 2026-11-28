# Preset format: `*.preset.json`, version 1

Decision: [ADR 001](adr/001-preset-format.md) · Sound layer: [SFZ-SUPPORT.md](SFZ-SUPPORT.md)
· Status: **specification**. The engine implements §4, §5 and §7 as `chromawave::engine::ExpressionMap`
(`engine/include/chromawave/engine/engine.hpp`, tests in `engine/tests/test_voices.cpp`).
The reader and validator are `chromawave::engine::preset::parse`
(`engine/include/chromawave/engine/preset.hpp`, tests in `engine/tests/test_preset.cpp`,
which load §1's example straight from this file). Fallbacks (§6) are applied by
`chromawave::engine::preset::resolve` (`engine/include/chromawave/engine/fallback.hpp`,
tests in `engine/tests/test_fallback.cpp`). The `character` block (§10) and its `osc.*`
targets are read by the same reader and played by `Engine::setCharacter`
([CHARACTER.md](CHARACTER.md), tests in `engine/tests/test_character.cpp`). Not implemented
yet: saving (so unknown keys are reported but not yet kept).

A preset is a small JSON document. It names a sound and says how the player's per-note
expression shapes that sound. It never mentions a device or MIDI. Expression sources
are the canonical dimensions (`docs/EXPRESSION-MODEL.md` §1), so one preset plays on any
controller, and dimensions the controller lacks fall back explicitly or do nothing.

This document refines ADR 001. Where it differs from the ADR's example, this document
wins; the differences are listed in §9.

## 1. Example

```json
{
  "format": "chromawave-preset",
  "version": 1,
  "meta": {
    "name": "Glass Pad",
    "author": "example",
    "license": "CC-BY-4.0",
    "tags": ["pad"],
    "description": "Pressure opens the filter; glide bends each note."
  },
  "sound": { "sfz": "sounds/glass-pad/glass-pad.sfz" },
  "expression": {
    "strike": { "target": "amp.velocity" },
    "press":  { "target": "filter.cutoff", "amount": 3.0, "curve": "linear",
                "base_hz": 400, "fallback": "mod_wheel" },
    "glide":  { "target": "pitch", "amount": 1.0 },
    "slide":  { "target": "filter.resonance", "amount": 12, "fallback": "none" },
    "lift":   { "target": "amp.release", "amount": 1.0, "fallback": "none" }
  },
  "harmony": {}
}
```

## 2. Top level

| key | type | required | meaning |
|---|---|---|---|
| `format` | string | yes | always `"chromawave-preset"` |
| `version` | integer | yes | major version, `1` here. Readers reject a major version they don't know |
| `meta` | object | yes | §3 |
| `sound` | object | yes | exactly one sound kind: `{ "sfz": "<path>" }` today. A synth kind is added later without changing `expression` or `harmony` (ADR 002) |
| `expression` | object | no | §4. If missing, the defaults in §4.3 apply |
| `harmony` | object | no | scale, quantise, chord and arp settings: [HARMONY.md](HARMONY.md) §6 (WP-8) |
| `character` | object | no | oscillator character: start phase, drift, pulse width, unison, shape, sync, drive, wavetable (§10, [CHARACTER.md](CHARACTER.md), WP-12). If missing, every setting is clean |

General rules (ADR 001):

* Unknown keys inside a known version are ignored (and kept on save).
* Paths are relative to the preset file and use `/`. Absolute paths and URLs are
  rejected.
* Files are UTF-8 JSON.

## 3. `meta`

| key | type | required |
|---|---|---|
| `name` | string | yes |
| `license` | SPDX identifier (e.g. `CC0-1.0`, `CC-BY-4.0`) | yes; a preset without one is rejected |
| `author` | string | no |
| `tags` | array of strings | no |
| `description` | string | no |

## 4. `expression`

### 4.1 Sources

One mapping per source in v1. A source is a key of `expression`:

| source | canonical field (`NoteEvent`) | range |
|---|---|---|
| `strike` | `velocity` at note-on | 0–1 |
| `press` | `pressure` | 0–1 |
| `glide` | `bendSemis` (per-note bend) | semitones, signed. The range comes from the device profile, not the preset |
| `slide` | `timbre` | 0–1 |
| `lift` | `lift` at note-off | 0–1 |

### 4.2 Mapping object

| key | type | default | meaning |
|---|---|---|---|
| `target` | string | — (required) | one of §5 |
| `amount` | number | per target, §5 | how strongly the source moves the target, in the target's unit |
| `curve` | `"linear"`, `"square"`, `"sqrt"` | `"linear"` | shaping of a 0–1 source: x, x², √x. Not used for `glide` |
| `fallback` | `"none"`, `"mod_wheel"`, `"expression"` | `"none"` | where the value comes from when the controller lacks this dimension (§6). Not allowed on `strike` |
| `base_hz` | number | none | `filter.cutoff` only: the cutoff to use when the sound has no filter of its own |

A mapping with an unknown `target` or `curve` is skipped and reported. The rest of the
preset still loads.

### 4.3 Defaults when `expression` or a source is missing

| source | default |
|---|---|
| `strike` | `amp.velocity` (the sound's own velocity tracking) |
| `glide` | `pitch`, amount 1 |
| `press`, `slide`, `lift` | no mapping |

## 5. Targets (closed vocabulary, v1)

`x` is the shaped source value (0–1), or for `glide` the bend in semitones. Every target
sits on top of the sound's own value, called the **base**.

| target | allowed sources | effect | `amount` unit · default |
|---|---|---|---|
| `amp.velocity` | `strike` only | velocity sets amplitude through the sound's own velocity tracking (for SFZ: `amp_veltrack`, SFZ-SUPPORT §3.1). `amount` is ignored | — |
| `amp.gain` | any but `strike` | gain_dB = base + amount · x | dB · −12 (pressing makes it quieter) |
| `pitch` | `glide` | pitch = note + amount · bend | multiplier · 1 |
| `filter.cutoff` | any but `strike` | cutoff = base_cutoff · 2^(amount · x), where base_cutoff is the sound's `cutoff`, or `base_hz` if the sound has none | octaves · 2 |
| `filter.resonance` | any but `strike` | resonance = base + amount · x, clamped to 0–40 dB | dB · 6 |
| `amp.release` | `lift` | release time = base · 2^(amount · (2x − 1)): a soft release (x = 0) halves it at amount 1, and a fast one (x = 1) doubles it | octaves · 1 |
| `osc.drift` | `press`, `slide`, `lift` | drift wander = base + amount · x, clamped 0–50 cents | cents · 10 |
| `osc.pulse_width` | `press`, `slide`, `lift` | square duty = base + amount · x, clamped 0.05–0.95 | fraction · 0.4 |
| `osc.unison_detune` | `press`, `slide`, `lift` | unison detune = base + amount · x, clamped 0–100 cents | cents · 20 |
| `osc.shape` | `press`, `slide`, `lift` | edge shape = base + amount · x, clamped 0–1 | — · 1 |
| `osc.sync` | any but `strike` | sync ratio = base · 2^(amount · x / 12), clamped 1–16. With `glide`, x is the bend and the pitch does not bend | semitones · 12 |
| `osc.drive` | `press`, `slide`, `lift` | drive = base + amount · x, clamped 0–1 | — · 1 |
| `osc.wave_position` | `press`, `slide`, `lift` | wavetable position = base + amount · x, clamped 0–1 | — · 1 |

The `osc.*` targets shape the oscillator (SFZ generators); their base is the preset's
`character` setting (§10) and their definitions are in [CHARACTER.md](CHARACTER.md). On a
sample sound they have no effect.

If the sound has no filter and the mapping has no `base_hz`, a `filter.*` mapping has no
effect. This is reported when the preset loads, not when it plays.

Targets are clamped to their valid ranges after modulation: cutoff to 10 Hz up to 0.45 ×
the sample rate, and gain to at most +24 dB **(ours)**.

## 6. Absent dimensions and fallbacks

Each dimension on a controller is native, emulated or absent
(`docs/EXPRESSION-MODEL.md` §0).

* **Native or emulated:** the mapping reads the per-note value.
* **Absent, `fallback: "none"`:** the target stays at its base. Nothing is synthesised
  (SPEC §5.1).
* **Absent, `fallback: "mod_wheel"` or `"expression"`:** the mapping reads that global
  control (CC1 or CC11, 0–1) for every note. It's the same value for all notes, so it is
  not per-note expression, and the UI says so.

Global controls are not part of `NoteEvent`. The host passes them to the engine
separately (`Engine::setGlobal`, or `controlChange` for a raw CC1 / CC11 message).

How this is applied. `preset::resolve(preset, capabilities)` turns a preset and the
device's declared `Capabilities` into the `ExpressionMap` the engine plays: each mapping
keeps its target, amount and curve and gets a source (per-note, off, mod wheel or
expression). The decision uses the capabilities only, never a device name. Rules where
the text above is silent:

* A dimension is present when its capability names a per-note source: press `POLY_AT`,
  `CHANNEL_AT` or `BOTH`; glide `PER_NOTE_BEND`; slide `PER_NOTE_TIMBRE`; lift
  `NOTE_OFF_VELOCITY`. `GLOBAL_WHEEL` and `GLOBAL_CC` are global controls, not per-note
  values, so the dimension counts as absent and its fallback applies
  (`docs/EXPRESSION-MODEL.md` §0.3). Capabilities have no emulated state yet, so present
  means native **(ours)**.
* An absent dimension with `fallback: "none"` ignores per-note values even when events
  carry them **(ours)**. Since ADR 005 the core no longer sends a lift on devices without
  `NOTE_OFF_VELOCITY` (capture `034_orchid_bidir.jsonl`: note-offs `80 nn 00` carry no
  lift), so this rule is a guard rather than a workaround.
* Until the host has sent a value for a global control, a mapping that falls back to it
  has no value and its target stays at its base **(ours)**.
* `lift` reads its fallback control once, at the note-off, like the per-note lift
  **(ours)**.
* For `glide`, the control's 0–1 value takes the place of the bend in semitones:
  pitch = note + amount · x, with no curve **(ours)**.
* `controlChange` takes CC1 and CC11 from any channel **(ours)**.

## 7. Smoothing

Controllers send pressure and bend as steps (LUMI pressure arrives at about 20 Hz:
`docs/EXPRESSION-MODEL.md` §3). The engine ramps every modulated target linearly to its
new value over **5 ms** **(ours)**. Presets cannot change this in v1.

## 8. Bundles

A shareable bundle is a folder or zip holding one or more `*.preset.json` files and the
sounds they name (ADR 001). Every file in a bundle must be redistributable under its
stated licence; non-commercial content is never bundled (ADR 002 rule 6).

## 9. Changes from ADR 001's example

| ADR 001 | here | why |
|---|---|---|
| `"format": "roli-preset"` | `"chromawave-preset"` | the project is not ROLI's, and the core library was renamed |
| `curve: "exp"` | `"square"` | names the actual shape |
| `glide.range_semitones` | `glide.amount` (multiplier) | bend range belongs to the device profile (CLAUDE.md: LUMI sends no RPN), so a preset scales the bend rather than redefining its range |
| `release.time` | `amp.release` | consistent `group.parameter` names |
| no `base_hz` | `base_hz` on `filter.cutoff` | sample instruments often have no filter, and "pressure opens the filter" still has to work |

## 10. `character`

Oscillator character (WP-12). Each key, its range, default and meaning are specified in
[CHARACTER.md](CHARACTER.md); every default is the clean oscillator, so a preset without
this block sounds as before. It applies to oscillator sounds (SFZ built-in generators); sample
voices are unaffected. A value out of range or of the wrong type, or an unknown key, is a
warning, and that setting stays clean **(ours)**.

| key | type | range · default |
|---|---|---|
| `seed` | integer | 0–4294967295 · 0 |
| `start_phase` | `{ "mode": "reset" \| "free" \| "random", "amount": 0–1 }` | `reset`, amount 1 |
| `drift` | `{ "amount": cents, "offset": cents, "rate": Hz }` | 0–50 · 0, 0–50 · 0, 0.01–20 · 0.5 |
| `pulse_width` | number | 0.05–0.95 · 0.5 |
| `unison` | `{ "voices": integer, "detune": cents, "spread": 0–1 }` | 1–8 · 1, 0–100 · 0, 0–1 · 0 |
| `shape` | number | 0–1 · 0 |
| `sync` | number (ratio) | 1–16 · 1 |
| `drive` | number | 0–1 · 0 |
| `wavetable` | `{ "table": "harmonic" \| "odd", "position": 0–1 }` | none, position 0 |

Example (read by `test_preset`): two drifting, spread oscillators reading the built-in
`harmonic` table, pressure sweeping its position and slide widening the detune.

```json
{
  "format": "chromawave-preset",
  "version": 1,
  "meta": { "name": "Wide Table", "license": "CC0-1.0" },
  "sound": { "sfz": "sounds/osc/sine.sfz" },
  "character": {
    "start_phase": { "mode": "free" },
    "drift": { "amount": 2, "rate": 0.3 },
    "unison": { "voices": 2, "detune": 7, "spread": 0.8 },
    "wavetable": { "table": "harmonic", "position": 0.2 }
  },
  "expression": {
    "press": { "target": "osc.wave_position", "amount": 0.6, "fallback": "mod_wheel" },
    "slide": { "target": "osc.unison_detune", "amount": 20 }
  }
}
```
