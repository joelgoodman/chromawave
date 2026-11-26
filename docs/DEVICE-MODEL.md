# Device model — LUMI Keys Studio Block

Source: ROLI Dashboard 4.7.2 "EDIT" panel for this unit (screenshot, 2026-11-20),
plus captures `001`–`003`.

## Dimensions — 4D, not 5D

ROLI's own product comparison states that **"the sliding gesture is exclusive to
Seaboards"**, because slide needs a continuous surface; LUMI Keys has discrete keys.
LUMI Keys Studio Edition is therefore **4D**:

| dimension | control in Dashboard | MIDI output |
|---|---|---|
| **Strike** | S-curve editor | note-on velocity |
| **Glide** | `Key Pitch Bend Amount`, `Pitch Bend Range`, per-mode `Enable Pitch Bend` | per-note pitch bend |
| **Press** | linear curve + `Pressure Tracking` | channel pressure (default) **or poly aftertouch** |
| **Lift** | linear curve | note-off velocity |

There is **no slide / timbre / CC74 dimension.** Any spec or engine path that expects
CC74 from this device is wrong for this hardware. (The *sound* side supports CC74 —
the Expression grid on MakeBox uses press × slide — but this controller cannot
produce the slide axis; a host that wants that dimension must synthesise it.)

`Pressure Tracking` is the open branch: the shipped default is channel pressure
(confirmed in capture `002`), but the same control can select polyphonic aftertouch,
which changes the message type per note from `D0` to `A0`. Must be captured, not
assumed.

## Per-mode gating (the reason captures showed no bend)

Dashboard defines four keybed modes, each with independent switches:

| mode | name | pitch bend | pressure |
|---|---|---|---|
| 1 | Rainbow | **on** | on |
| 2 | Pro | **off** | on |
| 3 | Piano | off | off |
| 4 | Stage | **on** | off |

The unit was on **Mode 2**, so pitch bend was suppressed at the device — no host
setting could have produced it. Captures `001`/`002` are therefore correctly
bend-free, and their absence of bend is *not* a protocol defect.

## MIDI state as configured (capture-time)

| field | value |
|---|---|
| MIDI Mode | MPE |
| Pitch Bend Range | 48 semitones |
| MPE Zone | Lower |
| No. MIDI Channels | 15 (channels 2–16, confirmed by capture) |
| Octave | −1 |
| Transpose | 0 |
| Key | D |
| Scale | Major |
| Key Pitch Bend Amount | 1 |
| Pressure Tracking | Channel Pressure |
| Pitch Bend Tracking | Last Played |
| Active Mode | Mode 2 (Pro) |
| Brightness | 100 |

Colour scheme per mode (Rainbow / Pro / Piano / Stage) plus global key colour and
root key colour — the LED side is a per-key colour map, not a pixel grid.

## Consequences for the spec

1. The device stream is **notes + channel pressure + (conditionally) pitch bend**.
   Bend range and availability are per-mode, and bend is per-note on the note's own
   channel.
2. "Glide" is implemented as **pitch bend across the key boundary**, gated by
   `Enable Pitch Bend` — to be confirmed by capture with Mode 4 active.
3. Any abstraction must model **keybed mode** as first-class state, because it
   changes the emitted message set, not just the sound.
