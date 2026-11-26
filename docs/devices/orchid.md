# Device profile — Telepathic Instruments Orchid

Measured 2026-11-26, firmware **4.0.1**.

## Identity (from `ioreg`)

```
VID 0x37BE (14270)   PID 0x0001   bcdDevice 0x0400
class 0xEF (composite, IAD)
serial IXXXXXXXXXXXXXXX
vendor "Telepathic Instruments"   product "Orchid"
```

CoreMIDI: one source and one destination, both named `Orchid`, both
`driverOwner = com.apple.AppleMIDIUSBDriver`, `protocolID = 1` (MIDI 1.0),
`offline = 0`. It is a plain class-compliant MIDI 1.0 device.

## Activation

Documented as a **user-selected USB mode** at boot ("Select USB Mode"). Until the
choice is made the device supplies power only and does **not** enumerate as a USB
device at all — confirmed: `ioreg` showed zero devices, then `Orchid` appeared the
moment the mode was selected (`captures/usbwatch_orchid.txt`).

Observed stall: with **clock source = External via USB** and no clock arriving, the
Orchid produced no MIDI output while still sounding locally. Sending MIDI clock +
start from the host restored output. **Probable, not proven** — the same session also
involved the operator starting to play, so this needs a controlled retest before it
is treated as fact.

## Channel map (measured, `captures/034_orchid_bidir.jsonl`)

| channel | content | evidence |
|---|---|---|
| 1 | **Performance** — the notes you hear | `90 3D 29`, `90 42 29`, `90 38 29` |
| 2 | Bass | documented; not yet captured |
| 3 | **Chord** — raw block chord | `92 3D 29`, `92 42 29`, `92 38 29` |
| 4 | Drums (new in 4.0.1) | documented; not yet captured |

A single chord produced **three notes on channel 1 and the same three on channel 3
simultaneously** (notes 56, 61, 66; velocities 24 and 41 observed), then matching
note-offs. So the device duplicates its harmony across two channels by design; a host
must not treat that as a chord plus a transposition.

## Expression

None. No pressure, no per-note bend, no timbre, no release velocity observed in any
capture. Notes carry pitch, velocity and channel only. This is expected for a chord
instrument, and it is the important test case for the model: a device with **zero**
expressive dimensions must still work, by degrading cleanly.

## Harmony

On-device chord engine (chord buttons, voicing dial, strum/arp). Per the vendor's own
documentation, **incoming MIDI does not trigger the chord logic**, so the engine is
not usable as a host-driven transform. Host-side harmony must therefore be the
canonical path, with the device's own engine bypassed when the host is generating
chords.

## Still to capture

1. Channel 2 (bass) and channel 4 (drums) content.
2. Chord-channel behaviour while changing chord buttons / voicing dial.
3. Whether the clock-stall is real (set external clock, send no clock, play).
4. Any CC traffic at all (dial turns) — none seen so far.
