# Character: what makes Chromawave's sound its own (WP-12)

Status: **built**, 2026-11-27. All eight planned features are in the engine:
`chromawave::engine::Character` (`engine/include/chromawave/engine/character.hpp`), played
by `Engine::setCharacter` and the oscillator code in `engine/include/chromawave/engine/engine.hpp`,
read from a preset's `character` block by `preset::parse` (`preset.hpp`). Tests:
`engine/tests/test_character.cpp` (the sound) and `engine/tests/test_preset.cpp` (the preset
syntax; it reads the example below straight from this file).

The WP-11 oscillator is deliberately clean: phase 0 at every note, exact pitch, fixed
50 % square. That is the right reference to test against, but it is not a sound people
seek out. This package adds the character on top, **as our own design**, never as a model
of one named instrument. We describe each behaviour in its own terms (for example
"pitch drift"), not as "sounds like product X", and we do not measure or match other
products' engines (CLAUDE.md: nothing from `../tech-stuff`; product goal: an alternative,
not a clone).

## Principles

1. **Clean stays available.** Every imperfection has an amount, and amount 0 reproduces
   today's output exactly, so the existing `test_osc` values stay valid.
2. **Deterministic.** Randomness comes from a seeded generator, so renders and tests
   repeat. "Random" means per voice and per note, not per run.
3. **Expression first.** Where it makes musical sense, a parameter can be an `expression`
   target (PRESET-FORMAT §5). Pressure on pulse width or detune is more distinctive than
   any static setting.
4. **Real-time safe.** No allocation on the audio thread, as for WP-11.
5. **Preset format, not SFZ.** These are not SFZ opcodes. They live in our preset's own
   `character` block (ADR 001), so SFZ instruments still load unchanged.

How the principles are met:

* **Clean by default.** With no `character` block, and with every setting at its clean
  value, a voice plays the WP-11 oscillator code unchanged: `test_character` compares 50
  renders (every generator, a chord with pressure, bend and release) with the clean
  oscillator bit for bit, including renders where pressure drives a character target with
  amount 0 and where a mapped source never arrives. `test_osc` is unchanged (82 checks).
* **Which voices.** Character applies to oscillator voices (SFZ built-in generators,
  SFZ-SUPPORT §5) only; sample voices play exactly as before **(ours)**. A generator voice
  uses the character code when any setting differs from clean or an `expression` mapping
  names a character target; the choice is made at its note-on **(ours)**. Noise takes
  drive only.
* **Randomness.** Each oscillator of each note has its own xorshift32 generator, seeded
  from the preset's `seed`, the note's serial number in the engine and the unison index
  (murmur3 finaliser) **(ours)**. The same notes in the same order give the same sound on
  every run; changing `seed` changes it. Each oscillator draws its start phase, drift
  offset and first two wander points in that order whatever is switched on, so turning
  one setting on does not move another's random values.
* **Real time.** `setCharacter` builds a wavetable when one is named (it allocates, and
  stops sounding voices, like `setInstrument`); `noteEvent` and `render` never allocate
  (checked with every feature on).
* **Smoothing.** Character targets are ramped over 5 ms like every other target
  (PRESET-FORMAT §7).

## Signal path

Per oscillator voice and sample: for each unison oscillator, pitch = note + unison detune
+ drift offset + wander; the waveform (pulse width and shape applied, or a wavetable) is
read at that pitch, hard-synced if `sync` > 1; the oscillators are mixed at 1/√N and panned
by `unison.spread`; drive shapes the mix; then the voice's filter, envelope, gain and pan
run as before.

## 1. Start phase

| key | values | default |
|---|---|---|
| `start_phase.mode` | `reset`: every note at phase 0 (clean). `free`: each oscillator joins a free-running oscillator, as if it had run at its starting frequency since the engine was prepared (phase = frac(frames rendered × f / sample rate)). `random`: phase drawn uniformly from [0, `amount`) cycles | `reset` |
| `start_phase.amount` | 0–1, the random spread in cycles; only for `random` | 1 |

Amount 0: `reset`. With `sync` above 1 the slave starts at frac(master phase × ratio), as if
it had been running in sync **(ours)**. Measured: 32 random notes give 32 distinct phases
spread over 0.009–0.939 cycles; amount 0.25 keeps them in [0, 0.25); a free-running note
started at frame 1000, and a second at frame 4337, each match sin(2π f n / rate) to 1e-7.

## 2. Drift

| key | values | default |
|---|---|---|
| `drift.amount` | 0–50 cents: slow wander, ± this | 0 |
| `drift.offset` | 0–50 cents: fixed tuning offset per oscillator and note, drawn uniformly in ± this | 0 |
| `drift.rate` | 0.01–20 Hz: how often the wander picks a new point | 0.5 |

The wander moves between random points in [−1, 1], a new one every 1/`rate` seconds, with
smoothstep (3x² − 2x³) between them **(ours)**, scaled by `amount`. So it never leaves
± `amount`, and its slope is at most 1.5 × 2 × `amount` × `rate` cents per second. Each
unison oscillator drifts on its own. Amount 0 and offset 0: exact pitch.

Expression target `osc.drift`: wander amount = `drift.amount` + amount · x, clamped 0–50
cents. Measured: 24 notes with offset 10 spread over −9.2…+9.4 cents, each steady to 1e-4
cents; wander 8 cents at 1 Hz stays within −7.3…+7.4 cents over 10 s.

## 3. Pulse width

| key | values | default |
|---|---|---|
| `pulse_width` | 0.05–0.95: the fraction of each cycle a `*square` spends high | 0.5 |

Band-limited with a PolyBLEP at each of the two edges, as the clean square. The wave keeps
its peak level 1, so its mean is 2w − 1 (no DC correction, **ours**). Only `*square` uses it.

Expression target `osc.pulse_width`: width = `pulse_width` + amount · x, clamped 0.05–0.95.
Measured: duty and mean match w and 2w − 1 to 1e-4 for w = 0.05 … 0.95; at 2929.7 Hz,
w = 0.25 has −27.5 dB of non-harmonic power against −11.5 dB for a naive pulse.

## 4. Unison

| key | values | default |
|---|---|---|
| `unison.voices` | 1–8 oscillators per note | 1 |
| `unison.detune` | 0–100 cents: oscillator k of N sits at detune × (2k/(N−1) − 1), so the outermost two are at ± detune | 0 |
| `unison.spread` | 0–1: oscillator k is panned to spread × (2k/(N−1) − 1) with the region-pan balance law (SFZ-SUPPORT §3) | 0 |

The oscillators are summed and scaled by 1/√N **(ours)**, so N detuned oscillators sound at
about the level of one. Unison has its own budget: a note is one engine voice whatever N
is, and the oscillators never steal voices **(ours; answers the plan's open question)**.
With one voice, detune and spread do nothing.

Expression target `osc.unison_detune`: detune = `unison.detune` + amount · x, clamped 0–100
cents. Measured: 3 × 20 cents gives spectral peaks at 434.94, 440.00 and 445.12 Hz for A4
(440 · 2^(±20/1200)); 5 × 30 and 2 × 50 cents likewise to 0.05 Hz; spread 1 puts the low
oscillator hard left and the high one hard right.

## 5. Waveform shape

| key | values | default |
|---|---|---|
| `shape` | 0–1: softens the edges of `*saw` and `*square` | 0 |

A saw's falling edge becomes a ramp lasting d = shape / 2 of a cycle (at 1 the saw is a
triangle). Each square edge becomes a ramp lasting d = shape × min(w, 1 − w), centred on
the clean edge, so the duty cycle is unchanged (at shape 1 and width 0.5 it is a triangle).
The corners are band-limited with PolyBLAMP. `*sine` and `*triangle` have no edges and are
left exactly as they are. Shape 0 is the clean edge.

Expression target `osc.shape`: shape = `shape` + amount · x, clamped 0–1. Measured: the
falling part of a 49 Hz saw lasts 0.0517, 0.2009 and 0.5000 of the cycle at shape 0.1,
0.4 and 1; at 2929.7 Hz a saw at shape 0.2 has −47.8 dB of aliasing against −29.4 dB for
the naive shaped saw.

## 6. Hard sync

| key | values | default |
|---|---|---|
| `sync` | 1–16: the ratio of the heard oscillator (slave) to the note's frequency (master) | 1 (off) |

The slave runs at ratio × f and restarts at phase 0 every time the master (at f, not heard)
completes a cycle, so the sound repeats at the note's pitch while its spectrum follows the
ratio. Every discontinuity inside a sample, the slave's own edges and corners and the
restart (its jump in value and in slope), gets the two-sample PolyBLEP / PolyBLAMP residual
at its exact fractional position, split between this sample and the next. The slave is the
region's waveform, with pulse width, shape or a wavetable. At ratio 1 the clean oscillator
plays. Moving into and out of sync carries the pending residual over **(ours)**.

Expression target `osc.sync`: ratio = `sync` × 2^(amount · x / 12), clamped 1–16, so
`amount` is in semitones. Sync is the one character target `glide` may drive: x is then
the bend in semitones, the note's pitch no longer bends (glide has one mapping), and
amount 1 moves the slave a semitone per semitone of bend **(ours)**. Measured: ratio 2
matches a saw an octave up to 3e-10; at ratio 2.5 and 2929.7 Hz, aliasing is −24.0 (saw),
−32.9 (square), −26.8 (triangle) and −39.8 dB (sine) against −7.1, −10.4, −11.0 and −28.0 dB
for naive sync of the same waves.

## 7. Drive

| key | values | default |
|---|---|---|
| `drive` | 0–1: saturation before the filter | 0 |

f(x) = tanh(k x) / tanh(k) with k = 10 × drive **(ours)**: a full-scale input stays at 1
and small signals gain up to k / tanh(k), so the effect depends on level. It is applied to
the mixed oscillators (per channel) before the filter; noise is driven too. To limit
aliasing it uses first-order antiderivative anti-aliasing (Parker, Zavalishin & Le Bihan,
"Reducing the aliasing of nonlinear waveshaping using continuous-time convolution",
DAFx-16): each output is f averaged along the line from the previous input to the current
one. That average stays within ±1, and it delays the signal by half a sample and rolls
off the top of the spectrum slightly (an average of neighbouring samples: −3 dB at a
quarter of the sample rate); drive 0 bypasses it completely.

Expression target `osc.drive`: drive = `drive` + amount · x, clamped 0–1. Measured: a
49 Hz sine at drive 0.5 matches the defined average to 3e-8 (and tanh half a sample late
to 4e-5); a saw at drive 0.3 and 2929.7 Hz has −31.4 dB of aliasing against −14.4 dB for a
driven naive saw.

## 8. Wavetables

| key | values | default |
|---|---|---|
| `wavetable.table` | `harmonic` or `odd` (built in) | none |
| `wavetable.position` | 0–1 | 0 |

A wavetable replaces the waveform of a pitched generator region (`*sine`, `*saw`,
`*square`, `*triangle`); pulse width and shape do not apply to it **(ours)**. Our own tables
are defined by an additive recipe **(ours)**: at position p, harmonic n has amplitude
p^(n−1) / n, every harmonic for `harmonic` and odd harmonics only for `odd`. Position 0 is a
sine; position 1 has the 1/n series of a saw (`harmonic`) or a square (`odd`); in between
the upper harmonics grow smoothly. Each table has 33 frames at positions f / 32, mixed
linearly between neighbours; each frame is 1024 samples, scaled so its fullest version
peaks at 1, and stored at 9 band limits (511, 255 … 1 harmonics). A note reads the fullest
version whose top harmonic is below Nyquist, so nothing aliases from the table itself.
Tables are built by `setCharacter`, off the audio thread.

Expression target `osc.wave_position`: position = `wavetable.position` + amount · x, clamped
0–1. Measured: harmonics 2–9 match p^(n−1) / n to 3e-5 at positions 0, 0.5 and 1; at
2929.7 Hz the table at position 1 has −92.9 dB of non-harmonic power.

Not built: loading user tables from files (needs a table format and a decision on
bundling) **(open)**. Changing band limit while a pitch glides is a step, not a crossfade
**(ours)**.

## Expression targets

All are in PRESET-FORMAT §5's closed vocabulary. `x` is the shaped source value (0–1), or
for `glide` the bend in semitones.

| target | allowed sources | effect | `amount` unit · default |
|---|---|---|---|
| `osc.drift` | `press`, `slide`, `lift` | wander = `drift.amount` + amount · x, 0–50 | cents · 10 |
| `osc.pulse_width` | `press`, `slide`, `lift` | width = `pulse_width` + amount · x, 0.05–0.95 | fraction · 0.4 |
| `osc.unison_detune` | `press`, `slide`, `lift` | detune = `unison.detune` + amount · x, 0–100 | cents · 20 |
| `osc.shape` | `press`, `slide`, `lift` | shape = `shape` + amount · x, 0–1 | — · 1 |
| `osc.sync` | any but `strike` | ratio = `sync` · 2^(amount · x / 12), 1–16 | semitones · 12 |
| `osc.drive` | `press`, `slide`, `lift` | drive = `drive` + amount · x, 0–1 | — · 1 |
| `osc.wave_position` | `press`, `slide`, `lift` | position = `wavetable.position` + amount · x, 0–1 | — · 1 |

A character target on a sample sound, or `osc.wave_position` without a wavetable, has no
effect. `test_character` replays `captures/002_slide_glide.jsonl` through `InputAdapter`
(LUMI profile) into a three-oscillator unison square with press → `osc.pulse_width`: at
893 settled points the width in use is 0.5 + 0.4 · pressure / 127 from the recorded
channel-pressure bytes, and every note sounds.

## Preset syntax

A top-level `character` object (PRESET-FORMAT §10). Every key is optional and the
defaults are the clean values above. A value that is out of range or of the wrong type,
and an unknown key, are reported as warnings and that setting stays clean; the rest of
the preset loads **(ours)**. `seed` is an integer 0–4294967295, default 0.

```json
"character": {
  "seed": 7,
  "start_phase": { "mode": "random", "amount": 1.0 },
  "drift": { "amount": 3, "offset": 2, "rate": 0.5 },
  "pulse_width": 0.4,
  "unison": { "voices": 3, "detune": 12, "spread": 0.5 },
  "shape": 0.1,
  "sync": 1.0,
  "drive": 0.2
}
```

## Decisions on the plan's open questions

* **Defaults:** clean. A preset that says nothing plays the WP-11 oscillator; character is
  opt-in per preset.
* **Unison and the voice limit:** unison has its own budget (up to 8 oscillators inside
  one engine voice); it never counts against the voice limit.

## Tests and where their expected values come from

`engine/tests/test_character.cpp`: amount 0 against the untouched clean oscillator, bit for
bit; frequencies from cents (f · 2^(c/1200)) by zero crossings and by spectral peaks;
duty cycle, mean (2w − 1) and edge widths from the definitions above; the saw at shape 1
against an ideal triangle; free-running phase against sin(2π f n / rate); drift bounds
from its stated range and slope; ratio-2 sync against the clean saw an octave up; drive
against tanh averaged by numerical integration; table spectra against p^(n−1) / n;
aliasing against naive versions of each waveform computed in the test; determinism and
seed dependence; no allocation; and the 002 capture replay above.
