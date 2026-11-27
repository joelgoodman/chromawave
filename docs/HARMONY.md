# Harmony: scales, chords and arpeggios (WP-8)

Status: **specification**, implemented in `core/include/chromawave/harmony.hpp`, tests in
`core/tests/test_harmony.cpp`. Preset block: §6. Owner: WP-8 (SPEC §8).

Harmony is a host-side stage between the input adapter and everything that consumes
notes (the engine, the MIDI router):

```
InputAdapter ──NoteEvent──▶ Harmony: scale ─▶ chord ─▶ arp ──NoteEvent──▶ Engine / NoteRouter
```

It reads and writes canonical `NoteEvent`s only. It never sees MIDI, a device name or a
transport. Every stage can be off; with all three off, harmony passes notes through
(only ids change, §1.2).

Choices marked **(ours)** are this project's design, not taken from another product.
Music theory used here (scale interval sets, stacking thirds) is standard and not cited.

## 1. Events

### 1.1 Kinds

`NoteEvent` has no kind field. Harmony reads kinds the same way the engine does
(`engine/include/chromawave/engine/engine.hpp`, from `core/include/chromawave/input.hpp`):

| shape | kind |
|---|---|
| `lift` has a value | note-off |
| `pressure`, `bendSemis` or `timbre` has a value | per-note update |
| otherwise | note-on |

Harmony writes the same shapes.

### 1.2 Ids

Every event harmony emits gets an id that harmony allocates: a counter from 0 inside
each `Harmonizer` instance. An input note maps to one or more output notes, and the map is
fixed at note-on. Ids are therefore unique among everything harmony emits, including
notes it passes through unchanged, and never collide with input ids **(ours)**.

### 1.3 Expression follows the key

A note's expression belongs to the key that was played. When an input note produces
several output notes (a chord, or arp steps), every update to the input note
(`pressure`, `bendSemis`, `timbre`) is copied to each of its output notes that is
sounding. Absent dimensions stay absent: harmony copies only what the update carries.

Pitch on output updates and note-offs is the output note's own pitch, not the input's.

### 1.4 Note-offs harmony makes up

The arpeggiator ends notes at the end of their gate, when no key was released. Those
note-offs carry `lift = 0`: the frozen `NoteEvent` marks note-offs by `lift` being set,
and 0 is what `InputAdapter` already emits for a note-off without release velocity
(`9n` velocity 0, `input.hpp`). An engine `lift` mapping therefore treats them as a soft
release. A kind field would remove this, and needs an ADR (frozen header).

When a key is released and that ends its output notes directly (scale and chord stages),
the output note-offs carry the key's real `lift`.

### 1.5 Roles and on-device harmony

Only `PartRole::Performance` notes go through the stages. Notes of every other role pass
through unchanged except for their id. Reason: the Orchid already sends its own chord
part on channel 3 as well as on channel 1 (SPEC §4.1, `captures/034_orchid_bidir.jsonl`),
and harmonising that part again would turn chords into chords of chords.

A device whose profile says `harmony: ON_DEVICE` may already have harmonised its
Performance part too (the Orchid sends each chord on channel 1 as well). Harmony does not
detect this. The host shows a warning when a preset turns on chords or arp for such a
device, and the user decides. This follows from the capability, not the device name.

### 1.6 Changes while notes are held

Settings changes apply to notes that start after the change. A held note keeps the
outputs it started with until it is released **(ours)**, so a held chord is never left
with a hanging note. The arpeggiator re-reads its settings at each step: a new rate or
pattern applies from the next step, and if the arp has been turned off it stops there.
Keys held through that stay silent until they are played again **(ours)**.

## 2. Scale

A scale is a root pitch class (0 = C … 11 = B) and a set of pitch classes given as
semitone intervals from the root.

| name | intervals |
|---|---|
| `chromatic` | 0 1 2 3 4 5 6 7 8 9 10 11 |
| `major` | 0 2 4 5 7 9 11 |
| `natural_minor` | 0 2 3 5 7 8 10 |
| `harmonic_minor` | 0 2 3 5 7 8 11 |
| `melodic_minor` | 0 2 3 5 7 9 11 |
| `dorian` | 0 2 3 5 7 9 10 |
| `phrygian` | 0 1 3 5 7 8 10 |
| `lydian` | 0 2 4 6 7 9 11 |
| `mixolydian` | 0 2 4 5 7 9 10 |
| `locrian` | 0 1 3 5 6 8 10 |
| `major_pentatonic` | 0 2 4 7 9 |
| `minor_pentatonic` | 0 3 5 7 10 |
| `blues` | 0 3 5 6 7 10 |

A custom scale gives its own intervals (1–12 distinct values in 0–11, 0 included).

### 2.1 Quantise

With quantise on, a note-on's pitch moves to the nearest pitch in the scale. When two
scale pitches are equally near, the lower one wins **(ours)**. Results outside 0–127 are
not possible: 0 and 127 are moved inward only if out of scale, and the search stays in
range. Bend is not quantised; glide stays continuous on top of the quantised note.

## 3. Chords

The chord stage turns one Performance note into several. Output notes share the input's
velocity. Notes outside 0–127 are dropped. At most 8 notes per chord.

### 3.1 `fixed`

The same semitone intervals on every key, e.g. `[0, 4, 7]`. Intervals are −48…+48 and
must include 0 (the played key) **(ours)**.

### 3.2 `diatonic`

Stack every other scale degree on the played key, `notes` of them (2–7). In a
seven-note scale that stacks thirds: 3 notes give triads, 4 give seventh chords. In other
scales it stacks the same way (in a pentatonic scale, every other degree).

If the played key is not in the scale (quantise off), the chord is built on the scale
pitch quantise would pick (§2.1), then moved by the difference, so the played key is
always the root **(ours)**.

### 3.3 Voicing

`inversion` (0 … notes − 1) moves that many of the lowest notes up an octave. `spread`
moves the 2nd note (of the inverted chord) up an octave, opening a close voicing. Both
default to off **(ours)**.

## 4. Arpeggiator

The arpeggiator plays the notes held after the chord stage, one at a time, on a beat
grid. It has no clock of its own: the host passes beat positions (from the DAW transport
in the plugin, from its own tempo in the standalone app).

### 4.1 Timing

* `rate` is the step length in beats (quarter notes): `1/4` = 1, `1/8` = 0.5, `1/16` =
  0.25, `1/32` = 0.125, triplets `1/8t` = 1/3, `1/16t` = 1/6.
* Steps fall on multiples of the step length, so the arp stays in time with the bar.
  The first step after a key goes down from silence is the next grid point at or after
  it **(ours)**.
* A step's note ends `gate × step` later (gate 0.05 … 1). At gate 1 the note-off comes
  before the next step's note-on at the same beat.
* If no key is down when a step falls due, the arp stops; the sounding note still
  finishes its gate. The next key-down starts the pattern again from its first note, on
  the next grid point **(ours)**.

### 4.2 Patterns

The note list is the held notes, then the same notes up 12, 24 … semitones for
`octaves` 2–4 (notes above 127 are dropped).

| pattern | order |
|---|---|
| `up` | low to high |
| `down` | high to low |
| `up_down` | low to high to low, ends not repeated: for a b c → a b c b, a b c b … |
| `as_played` | order of key-down, then octaves |
| `random` | uniform pick each step from a seeded generator (xorshift32), so a seed replays the same notes |

Step k plays entry k mod list length. Keys going down or up between steps change the
list; the step counter keeps counting **(ours)**.

### 4.3 Expression

An arp note takes the velocity of the held note it came from, and its expression
follows that key (§1.3) while the note sounds. Because a note-on cannot carry expression
(§1.1), a new arp note whose key already has pressure, glide or slide is followed at the
same beat by an update carrying the key's latest values.

## 5. API

```cpp
chromawave::harmony::Settings s;              // all stages off by default
s.quantize = true; s.scale = Scale::named("dorian", 2);
s.chord = Chord::diatonic(3);
s.arp = Arp{Pattern::Up, 0.25, 1, 0.5};

chromawave::harmony::Harmonizer h;
h.setSettings(s);
h.process(event, beat, sink);   // sink(const NoteEvent&, double beat)
h.advance(toBeat, sink);        // arp steps up to toBeat
```

`process` and `advance` never allocate (fixed capacity: 32 held keys, 8 chord notes;
keys beyond 32 are ignored and counted in `dropped()`). `sounding()` counts notes harmony
has started and not ended.

Tests: `core/build/test_harmony` (143 checks). The capture checks replay
`captures/005_studio_mode_bend_long.jsonl` through a fixed triad (every pressure and bend
update reaches all three chord notes, values computed from the raw bytes) and
`captures/034_orchid_bidir.jsonl` (the channel 3 chord part passes through unchanged while
channel 1 is harmonised).

## 6. Preset block

The preset's `harmony` object (PRESET-FORMAT.md §2). Every key is optional; a missing
key means that stage is off.

```json
"harmony": {
  "scale": { "root": "D", "name": "dorian" },
  "quantize": true,
  "chord": { "kind": "diatonic", "notes": 4, "inversion": 0, "spread": false },
  "arp": { "pattern": "up_down", "rate": "1/16", "octaves": 2, "gate": 0.5, "seed": 1 }
}
```

| key | values |
|---|---|
| `scale.root` | `C`, `C#`/`Db` … `B` |
| `scale.name` | §2 names, or `scale.intervals` for a custom scale |
| `quantize` | boolean, default `false` |
| `chord.kind` | `fixed` (with `intervals`) or `diatonic` (with `notes`, needs `scale`) |
| `arp.pattern` | §4.2 names |
| `arp.rate` | §4.1 names |
| `arp.octaves` | 1–4, default 1 |
| `arp.gate` | 0.05–1, default 0.5 |
| `arp.seed` | integer, default 1; only for `random` |

Read by `engine/include/chromawave/engine/preset.hpp`; `engine/tests/test_preset.cpp`
loads the example above straight from this file. A bad value turns that stage off with a
warning, and the rest of the preset still loads **(ours)**.
