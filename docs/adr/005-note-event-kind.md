# ADR 005 — NoteEvent carries its kind; lift is absent when the device has none

Date: 2026-11-27
Status: accepted

## Context

`NoteEvent` (`core/include/chromawave/canonical.hpp`) has no field saying what the
event is. Every consumer infers it from which optional fields are set:

| consumer | rule |
|---|---|
| `engine/include/chromawave/engine/engine.hpp` `noteEvent` | `lift` set → note-off; `pressure`/`bendSemis`/`timbre` set → update; else note-on |
| `core/include/chromawave/harmony.hpp` `process` | `lift` set → release |
| `app/src/note_table.hpp` | `lift` set → note-off |
| `core/tools/replay.cpp`, `tools/check.sh` | a printed `lift=` marks a note-off |

So `lift` doubles as the note-off marker, and `InputAdapter::noteOff`
(`core/include/chromawave/input.hpp`) must set it on every note-off,
`lift = velocity / 127`, whatever the profile declares. On a device whose profile
says `lift: NONE` that is a synthesised dimension, which CLAUDE.md forbids ("Absent
dimensions stay absent (`std::optional`), never defaulted or synthesised") and
EXPRESSION-MODEL §0.1 rules out ("a value we invent is worse than no value").

Evidence: every note-off in `captures/034_orchid_bidir.jsonl` is `8n nn 00`, the
Orchid profile and the generic profile declare `lift: NONE`, and yet
`chromawave_replay ../captures/034_orchid_bidir.jsonl --device orchid` prints
`lift=0.00` on all 6 note-offs. Preset fallbacks (`engine/include/chromawave/engine/fallback.hpp`)
already have to ignore that value for devices without lift, a workaround for the same
problem.

## Decision

Add an explicit kind to `NoteEvent`, and stop using optional fields to signal it.

```cpp
enum class NoteKind : uint8_t { On, Update, Off };

struct NoteEvent {
    NoteKind kind = NoteKind::On;    ///< what the event is; never inferred from fields
    int id = -1;
    // ... all existing fields unchanged ...
    std::optional<float> lift;       ///< release velocity, 0..1; set only on Off events,
                                     ///< and only when the device declares NOTE_OFF_VELOCITY
};
```

Rules:

1. `InputAdapter` sets `kind` on every event it emits: `On` for a note-on with
   velocity > 0, `Off` for `8n` and for `9n` with velocity 0, `Update` for pressure,
   bend and timbre.
2. `InputAdapter` sets `lift` on an `Off` only when the profile declares
   `lift: NOTE_OFF_VELOCITY`. Otherwise `lift` stays empty.
3. Consumers switch on `kind`. No consumer infers the kind from which optionals are set.
4. Harmony's generated note-offs (arpeggiator gate ends, `HARMONY.md` §1.4) become
   `kind = Off` with **no** `lift`: no key was released, so there is no release velocity.
   They used to carry `lift = 0` only as a note-off marker. Note-offs caused by a released
   key still pass on that key's real `lift`.

`kind` defaults to `On`, so existing aggregate initialisation still compiles. Code
that builds an update or a note-off must set `kind`.

## Consequences

Migrated in the same change (CLAUDE.md: all callers updated with the signature):

* `core/include/chromawave/canonical.hpp`: `NoteKind`, `NoteEvent::kind`.
* `core/include/chromawave/input.hpp`: rules 1 and 2.
* `core/include/chromawave/harmony.hpp`: dispatch on `kind`; emitted events carry
  `kind`.
* `core/include/chromawave/router.hpp`: unchanged API (separate `noteOn` / `noteOff` /
  `update` methods); its callers dispatch on `kind`. A note-off without `lift` sends
  release velocity 0, as today.
* `engine/include/chromawave/engine/engine.hpp`: `noteEvent` dispatches on `kind`.
  A note-off without `lift` leaves the lift source absent (the preset's `lift`
  fallback then applies as PRESET-FORMAT §6 says).
* `app/src/clap_notes.hpp`, `app/src/note_table.hpp`, `app/src/plugin.cpp`: set and
  read `kind`.
* `core/tools/replay.cpp`: prints the kind on each line (`on` / `upd` / `off`).
* Tests that build events by hand set `kind`.
* `tools/check.sh` and the CLAUDE.md baseline for 034: note-offs are counted by
  `kind`, not by `lift=`. The baseline becomes "18 events, 6 note-offs, every
  note-off `id >= 0` and none with `lift`".

Replay output changes (a kind column, and no `lift=` on devices without lift), so the
029/002/034 baselines are re-recorded; the event and pressure counts stay the same.

Work packages: WP-1 and the core interfaces (owner of `canonical.hpp` / `input.hpp`),
WP-8 (harmony), WP-11/12 (engine), WP-4 (app). No device behaviour changes.

## Alternatives considered

* **Keep inferring, but use a sentinel lift (e.g. NaN) for "no lift".** Still a
  synthesised value, just a stranger one; every consumer would need to know the
  sentinel. Rejected.
* **Separate event types (`NoteOn`, `NoteOff`, `NoteUpdate`) in a variant.** Cleaner
  types, but every sink, queue and test changes shape, for no behaviour the kind field
  doesn't give. Rejected as more churn than the problem needs.
* **Leave `input.hpp` as it is and document the exception.** Contradicts a hard rule
  and pushes the workaround into every consumer (fallback.hpp already has one).
  Rejected.
