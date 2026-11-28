# Expression and device model (canonical)

Status: draft, 2026-11-20. This is the contract the C++ core implements. It exists so
that "support any expressive keyboard" is a set of declared capabilities and adapters,
not a pile of per-device special cases.

Test set: **LUMI Keys** (ROLI), **Kontrol S49 Mk3** (NI), **Orchid** (Telepathic
Instruments), plus "any generic class-compliant MIDI keyboard".

## 0. Principles

1. **Model capabilities, not devices.** A device is data: identity, transport,
   activation procedure, capability flags. Behaviour comes from capabilities.
2. **Three states per dimension: native, emulated, absent.** Never silently treat
   absent as emulated. The UI must show which is which.
3. **Never invent expression.** You can remap (poly-AT → per-note channel pressure) or
   derive (velocity → pressure curve). You cannot manufacture per-key glide from a
   global wheel. Anything lost in translation is logged and surfaced.
4. **Activation is a first-class state**, not an assumption. Every device is in one of:
   *unplugged, enumerating, needs-user-action, arming, ready, degraded, busy.*
5. **The spec is the capture corpus.** A capability is "native" only if a committed
   capture shows it.

## 1. Canonical event model

A superset; every field except pitch/velocity is optional.

```
NoteEvent
  id          stable per note instance (MPE channel, or note number, or allocated)
  pitch       float, includes per-note bend
  velocity    0..1            (strike)
  pressure    0..1   ?        (press / aftertouch)
  bend        semitones ?     (per-note glide)
  timbre      CC74-ish 0..1 ? (slide if the device has it)
  lift        0..1   ?        (release velocity)
  part        which engine/zone (default: single part)
  source      channel, device id, transport
```

Plus:

```
GlobalControl  pitchWheel(semitones), mod, expression, sustain, pedals, transport
DeviceState    identity, firmware, battery, mode, config values known, health
```

Mapping rules for `id` and channel ownership are the input adapter's job (§5).

## 2. Capability set

```
Transport      USB_MIDI_CLASS_COMPLIANT | BLE_MIDI | DIN_VIA_INTERFACE | VENDOR
Activation     NONE | SEND_KEEPALIVE | USER_SELECT_MODE | VENDOR_AGENT
Press          POLY_AT (A0) | CHANNEL_AT (D0) | BOTH | NONE
Glide          PER_NOTE_BEND (MPE) | GLOBAL_WHEEL | NONE
Slide          PER_NOTE_TIMBRE | GLOBAL_CC | NONE
Lift           NOTE_OFF_VELOCITY | NONE
Zones          SINGLE | MPE_LOWER | MPE_UPPER | MULTI_PART(n) | SPLIT
Lights         PER_KEY_WRITABLE | PASSIVE | NONE
Config         HOST_WRITABLE | DEVICE_ONLY | UNKNOWN
Harmony        ON_DEVICE (chords/arp/scale) | HOST_ONLY
```

`Config = DEVICE_ONLY` is a real state: the device's settings exist and matter, but we
cannot change them. The app must then *report* what it infers and what the user must
change by hand — that is the LUMI's current situation with keybed mode.

## 3. Capability matrix (measured / documented)

| capability | LUMI Keys | Kontrol S49 Mk3 | Orchid | generic (fallback, `core/profiles/generic-midi.json`) |
|---|---|---|---|---|
| transport | USB class-compliant (+BLE MIDI, untested) | USB class-compliant, MIDI 2.0 capable | USB class-compliant | not declared (any MIDI 1.0 port; the set has no "unknown" transport) |
| activation | **SEND_KEEPALIVE** (`endAPIMode`, ~5 Hz) — proven | USER_SELECT_MODE (MIDI mode vs NKS) + possible vendor agent | **USER_SELECT_MODE** ("Enable USB MIDI" on each boot) | NONE (§4) |
| press | CHANNEL_AT, ~20 Hz | **POLY_AT** (A0) | NONE | NONE: `Dn` is not read as per-note pressure, since the set has no global-press value (002 replays 0 pressured notes) |
| glide | **PER_NOTE_BEND**, ±1 st within 48 st range, per-mode gated | GLOBAL_WHEEL | NONE | GLOBAL_WHEEL: `En` is channel-wide, never per-note bend (005 replays 0) |
| slide | NONE | GLOBAL_CC (touch strip, CC11 by default) | NONE | NONE (CCs are global controls, §5 Plain) |
| lift | note-off velocity | release velocity — **unverified** | unverified | NONE (the release byte always exists but need not mean anything) |
| zones | MPE lower, ch 2–16 | single | **MULTI_PART(4)**: ch1 performance, ch2 bass, ch3 chord, ch4 drums (measured) | SINGLE, no channel roles; notes pair by (channel, pitch) on any channel (034, 035) |
| lights | **PASSIVE** (device-emitted LED frames observed; no host write decoded) | PASSIVE (Light Guide, vendor/NKS; **assume not MIDI-writable**) | unknown | NONE (§7) |
| config | DEVICE_ONLY today (write format seen, addressing open) | DEVICE_ONLY | DEVICE_ONLY | UNKNOWN |
| harmony | HOST_ONLY | **ON_DEVICE** (Scale/Chord/Arp) | **ON_DEVICE**, and *not* reachable over MIDI | HOST_ONLY (§6: the host's layer is canonical) |

Orchid facts from its own documentation: keyboard plays monophonically, chord buttons
generate chords, synth engines accept 16 voices of incoming MIDI, incoming MIDI does
**not** trigger its chord logic, channel 3 input is ignored.

## 4. Activation / ownership model

Every expressive controller in this set has a "who owns me" state. Three patterns:

| pattern | device | procedure | failure mode |
|---|---|---|---|
| none | generic | — | none |
| keepalive | LUMI | send `endAPIMode` every ~200 ms while open | silent device, MIDI endpoint still present |
| user-selected mode | Orchid, S49 | user picks USB MIDI / MIDI mode at boot or in settings | device enumerates as charging-only, or in NKS/vendor mode |
| transport state | Orchid | clock source must be satisfied (internal, or external + clock arriving) | **sounds locally but emits no MIDI** — measured, cause probable not proven |
| vendor agent | S49 | NI host agent may claim the unit | other clients see no traffic |

Requirements:

* Activation is a state machine with **explicit transitions and a timeout**, surfaced in
  the UI ("Keyboard is connected but not sending. Press it, or enable USB MIDI on the
  device.").
* A **health check** that distinguishes *endpoint exists* from *device is producing
  events*. Today's lesson: the CoreMIDI port existed the entire time the LUMI was
  dormant.
* A **device doctor**: identity, firmware, capability guess, and the last N raw messages,
  so user reports are actionable.

## 5. Adapters

### Input (device → canonical)

| adapter | used by | job |
|---|---|---|
| MPE | LUMI | channel→note id, `D0`→pressure, bend→per-note glide, reserve master ch |
| Poly-AT | S49 | single channel, note→id, `A0`→pressure by note |
| Plain | generic, Orchid | notes/velocity only; CC mapped globally |
| Multi-part | Orchid | channel→`part` (treble/bass/drums) |

### Output (canonical → synth)

| target | translation | loss |
|---|---|---|
| MPE | allocate channel per note, `D0` pressure, per-note bend | none for pressure/bend |
| Single + poly-AT | one channel, `A0` per note | per-note bend lost (global only) |
| Plain MIDI | one channel, channel pressure = last note | per-note identity lost |

The valuable case: an S49 (poly-AT) driving an MPE synth through the **MPE output
adapter** — per-note pressure preserved, which the S49 cannot do natively.

## 6. Harmony layer (chords / arp / scale)

Canonical behaviour is **host-side**, because:

* LUMI has none.
* Orchid's cannot be driven by MIDI, so it cannot be reused as a transform.
* S49 has one, but its chord/scale definition is not exposed as data.

So: one implementation, identical on all devices, with an option to **bypass** it when
the device is doing harmony itself (to avoid double transposition). Bypass must be
explicit, and the UI must say which layer is transposing.

A second hazard, measured on Orchid: a device may send the **same notes on more than
one part** (Performance on ch1 and the raw Chord on ch3, simultaneously). Parts
therefore need a **role** (`performance` / `chord` / `bass` / `drums`) and the pipeline
must not naively merge them — otherwise one chord becomes two.

## 7. Lights

Three tiers, and the app states which is active:

* **PER_KEY_WRITABLE** — no device yet. Requires a captured, decoded host write.
* **PASSIVE** — LUMI and S49 Light Guide. Reflects the device's own state; we can only
  observe, not write. The LUMI emits per-key colour/state messages (`0x30`/`0x50` on
  touch, `10 02` animation frames: `captures/029_cold_confirm.jsonl`, PROTOCOL.md), but
  no host write is decoded (OPEN-QUESTIONS #2; CLAUDE.md forbids LED writes until it is).
  Upgrade to PER_KEY_WRITABLE after a write is captured and verified.
* **NONE** — Orchid and generic devices. The on-screen UI is the only feedback.

Rule: never show a "light up the keys" control on a device that cannot receive it.

## 8. Device profile (data)

```json
{
  "id": "roli-lumi-keys",
  "match": { "vid": "0x2AF4", "pid": "0x0E00", "name_contains": "LUMI Keys" },
  "transport": "USB_MIDI_CLASS_COMPLIANT",
  "activation": { "kind": "SEND_KEEPALIVE", "packet_hex": "F0002110777D01020060F7", "period_ms": 200, "timeout_ms": 3000 },
  "capabilities": {
    "press": "CHANNEL_AT", "glide": "PER_NOTE_BEND", "slide": "NONE",
    "lift": "NOTE_OFF_VELOCITY", "zones": "MPE_LOWER",
    "lights": "PASSIVE", "config": "DEVICE_ONLY", "harmony": "HOST_ONLY"
  },
  "notes": "Bend amount is in semitones and gated per keybed mode; no RPN is sent."
}
```

Profiles live in the repo, one file per device, each citing its capture corpus.

## 9. Conformance per device

Minimum capture set (same protocol for every device):

1. idle 10 s     2. single note on/off     3. held note with pressure sweep
4. chord         5. glide/slide/wheel      6. lift (release velocity)
7. rapid repeat (pairing, dropped events)   8. mode change if the device has one

Acceptance:

* every note-on has a matching off (or is held at end, and is reported as such);
* declared capabilities all appear in the corpus, and undeclared ones do not;
* output adapter round-trip: capture → canonical → MPE → byte-diff where lossless;
* device doctor reports the same identity/firmware as the vendor tool.

## 10. Non-goals

* Custom firmware for any device.
* Writing to a device's proprietary light or config protocol unless captured first.
* Making a device expressive where the hardware has no sensor for it.
* NKS / Komplete Kontrol integration, or ROLI Dashboard replacement — we need the
  devices in plain MIDI mode, not to reimplement their ecosystems.

## 11. Open questions

1. LUMI: config-write addressing (`0x76`), LED frame semantics, BLE-MIDI behaviour.
2. S49: does it need MIDI mode before sending plain MIDI? Does the NI agent claim it?
   Is release velocity sent? Is the Light Guide writable at all?
3. Orchid: which channels/CCs carry what; is there any expression at all; does the
   "Enable USB MIDI" gate persist across power cycles?
4. Generic: how much of the capability set can be *discovered* at runtime versus
   requiring a profile? (Start with profiles; consider discovery later.)
