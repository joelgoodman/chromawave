# Character: what makes Chromawave's sound its own (WP-12)

Status: **plan**, 2026-11-27. Nothing here is built yet. Each item becomes a section with
its own contract and tests as it lands.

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
   engine block (ADR 001), so SFZ instruments still load unchanged.

## Planned features, in build order

| # | feature | what it does | expression target? |
|---|---|---|---|
| 1 | **Start phase** | each note starts at a free-running or random phase instead of 0, so repeated notes and chords are not identical | — |
| 2 | **Drift** | slow, small, per-voice pitch wander (cents), plus a fixed per-voice tuning offset | amount |
| 3 | **Pulse width** | variable square duty (5–95 %), still band-limited | yes: press → width |
| 4 | **Unison** | up to N stacked voices per note, detuned and spread in stereo | yes: press → detune |
| 5 | **Waveform shape** | soft-edged saw and square (rounded edges, slight curvature), as an amount | yes |
| 6 | **Hard sync** | a second oscillator reset by the first; the classic tearing sweep | yes: press/glide → sync ratio |
| 7 | **Drive** | soft saturation before the filter, level-dependent | yes |
| 8 | **Wavetables** | sweep through a table of single-cycle waves; ships with our own tables | yes: press/slide → position |

Items 1–5 are small and mostly change the existing oscillator. Hard sync and drive raise
aliasing, so they come with the aliasing test extended. Wavetables are the largest piece:
they need a table format, our own table content, and loading off the audio thread.

## How each lands

* A section in this file: parameters, ranges, defaults, and what amount 0 means.
* Preset fields in `docs/PRESET-FORMAT.md`, with an example that `test_preset` reads.
* Tests: amount 0 is bit-identical to the clean oscillator; the effect is measured
  (for example drift: pitch spread in cents across voices and over time; pulse width:
  duty measured from the output; unison: number of distinct frequencies); determinism;
  no allocation; aliasing where the feature adds harmonics.

## Open questions

* Do the character defaults (when a preset says nothing) stay clean, or carry a little
  drift and start-phase randomness? Proposed: clean defaults, character opt-in per preset.
* Whether unison counts against the voice limit or has its own budget.
