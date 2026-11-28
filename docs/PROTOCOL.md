# LUMI protocol — evidence log

Every entry cites a capture or a recovered file. Nothing here is inferred from
third-party repos; where a claim is still a hypothesis it is marked **H**.

Device under test: `LUMI Keys BLOCK`, VID `0x2AF4` (10996, ROLI Ltd.), PID `0x0E00`
(3584), `bDeviceClass 0` (composite), one configuration, `bcdDevice 0`.

## 1. Port inventory (CoreMIDI)

One input and one output, both named **`LUMI Keys BLOCK`**. There is no second
"lights"/"control" port visible to CoreMIDI. Therefore the LED/control protocol
must be multiplexed onto the same endpoint as the note stream (as SysEx), and any
claim of a separate light port is wrong for this device on macOS.

`tools/lumi_capture.py --list` reproduces this.

## 2. SysEx framing

All device-originated SysEx seen so far share one header:

```
F0 00 21 10 77 7D 00 00 00 00 <class> <...payload...> <chk> F7
   └─ 00 21 10 = ROLI manufacturer ID
             └─ 77 7D = product/message family for BLOCKS-era devices
                        └─ 00 00 00 00 = routing/address field (always zero so far)
```

Byte before `F7` behaves like a checksum. **H** Not yet identified — tested
`sum(payload)&0x7F`, `~sum`, and `sum+last`; none fit both observed messages. Needs
a larger sample before fitting.

### Observed message classes

| class byte | length | frequency | note |
|---|---|---|---|
| `0x20` | 15 | **exactly 1 Hz, permanently** | liveness heartbeat, payload `00 00 00 00 20 00 00`, chk `6D` |
| `0x10` | 20 | continuous while touched | 20-byte state messages, see §3 |
| `0x50` | 23 | occasional | 23-byte messages, payload ends `... 7C 07 00 40 00` |
| `0x10` | 70 | once, ~6.7 s after opening the port | large dump, **H** config/state announce |

The 1 Hz heartbeat is a free, always-present clock: useful for confirming the
device is alive and for aligning captures taken by different tools.

## 3. Note stream (capture `001`, `002`)

* Notes arrive on **channels 2–16 only** — classic MPE lower zone, master on ch1.
* Each note occupies its own channel; `note_on`/`note_off` pair counts matched
  exactly (55/55 in `001`, 8/8 in `002`).
* **Channel pressure** streams per note channel at up to ~20 msg/s (486 events on
  one channel during a single 25 s hold).
* **Zero CC messages of any kind** in either capture.
* **Zero pitch-bend messages** in either capture, including during a deliberate
  sideways glide across keys (`002`) — lateral movement was encoded as discrete
  `note_off`/`note_on`, not bend.
* Velocity observed 1–127; note range observed 36–59.

**Consequence:** the earlier state did not emit glide (bend) or slide (CC74). The
player's assumption "pitch bend = slide, CC74 = timbre" was therefore **not
satisfied by the device as configured** — glide was gated off by keybed Mode 2
(`docs/DEVICE-MODEL.md`), and the slide axis does not exist on this hardware at all.

### 3a. Pitch bend, measured (capture `005`, Mode 4)

After switching to a mode with `Enable Pitch Bend`, bend appears immediately.

* 81 bend events, channels 3–6, always on the note's own channel (per-note MPE).
* Observed 14-bit values **8021 … 8362**, i.e. **−171 … +170** around centre 8192.
* Dashboard on this unit: `Key Pitch Bend Amount = 1`, `Pitch Bend Range = 48`.

The arithmetic closes exactly: 1 semitone out of a 48-semitone range is
`8192 × 1/48 = 170.7`, which is the observed maximum. So **`Key Pitch Bend Amount`
is a magnitude in semitones, transmitted through the configured bend range**, and a
host that assumes the standard MPE range of 48 reproduces the intended pitch.

**No RPN or CC was observed in any capture** — including at app connect — so the
device does **not** announce its bend range. A host must be told the range out of
band (48 here). To be confirmed at cold-plug: a short capture during reconnect will
settle whether any RPN 0 (pitch-bend sensitivity) is emitted at enumeration.

## 4. Configuration vocabulary (from shipped source, not guessed)

`LittleFootLibrary/ConfigIds.littlefoot` — the complete config ID table:

| id | name | id | name |
|---|---|---|---|
| 0 | midiStartChannel | 15 | fixedVelocity |
| 1 | midiEndChannel | 16 | fixedVelocityValue |
| 2 | midiUseMPE | 17 | pianoMode |
| 3 | pitchBendRange | 18 | glideLockRate |
| 4 | octave | 19 | glideLockEnable |
| 5 | transpose | 20 | mode |
| 6 | **slideCC** | 21 | volume |
| 7 | **slideMode** | 22 | scale |
| 8 | octaveTopology | 23 | hideMode |
| 9 | midiChannelRange | 24 | **chord** |
| 10 | velocitySensitivity | 25 | **arpPattern** |
| 11 | glideSensitivity | 26 | tempo |
| 12 | slideSensitivity | 27 | rootKey |
| 13 | pressureSensitivity | 28 | transposeToKey |
| 14 | liftSensitivity | 30–32 | x/y/zTrackingMode |
| 40 | MPEZone | 33–36 | gamma/keyColour/brightness |

`*.littlefootModes/MPE.mode` gives the shipped MPE defaults as literal XML:
pitch bend range **48**, slide CC **74**, slide mode **Absolute**, 15 channels,
**Lower** zone, sensitivities strike 103 / glide 103 / slide 127 / pressure 103 /
lift 127.

So the mapping is configurable and slide CC is a *variable*, not a constant. The
spec must therefore be a **profile**, not a single stream.

## 5. Autochord / arpeggio are firmware, not LittleFoot

Exhaustive check across all 33 shipped `.littlefoot` files (Dashboard + Connect
payloads): `chord`, `arpPattern` appear **only** in `ConfigIds`, `ClusterSync` and
the `.mode` XML. No shipped program implements them. `chord` and `arpPattern` are
config values consumed by native firmware.

Consequence for Phase 2/3: they cannot be read from source and must be measured
from MIDI output. Consequence for the build: they keep working on-device, so the
host need not reimplement them to be useful — but to *replace* the device logic
the host must reproduce them exactly, which requires capturing each chord type and
arp pattern as a corpus.

## 6. Scale system (from `Scale.littlefoot`)

18 named scales as 12-bit masks, e.g. major `0xAB5`, minor `0x5AD`, harmonic minor
`0x9AD`, pentatonic major `0x295`, blues `0x4E9`, whole tone `0x555`, chromatic
`0xFFF`. Helper semantics recovered verbatim: `isPartOfScale`, `findNthNoteInScale`
(and a `getNumNotesInScale` that returns an uninitialised `count` — a genuine bug
in the shipped source, worth remembering if scale behaviour ever looks odd).

## 7. Checksum — solved, verified on 1388/1388 messages

ROLI publishes `roli_blocks_basics` (repo `WeAreROLI/roli_blocks_basics`, **ISC
licence**, i.e. permissive and quotable) which contains the encoder. The check byte
is:

```
c = len(payload) & 0xFF
for b in payload:  c = (c + (c*2 + b)) & 0xFF     # i.e. c = 3c + b
checksum = c & 0x7F
```

where `payload` is every byte after the 6-byte header `F0 00 21 10 77 <deviceIndex>`
and before the checksum. Verified against every SysEx message in `captures/*.jsonl`:
**0 failures**. `tools/sysex_checksum.py` holds the independent affine-sum search
that failed first — kept as the record of why the official source was needed.

The header is therefore: `F0`, ROLI ID `00 21 10`, family `77`, **device/topology
index** (`7D` here), then a 4-byte zero field, then a type byte.

## 8. Config writes (capture `006`)

Toggling one Dashboard checkbox produced exactly:

```
... 00 03 76 01 00 00 00 00 2A   (Enable Pitch Bend OFF)
... 00 03 76 05 00 00 00 00 6E   (Enable Pitch Bend ON)
```

* Message type bytes `00 03` — this device's numbering is **newer than the 2016
  Blocks enum**, so the published enum cannot be used as-is; measure, don't infer.
* Parameter byte `0x76`, value `0x01` ↔ `0x05`: the toggle is bit `0x04`.
* The official `roli_BlockConfigId.h` gives the full ID table including
  `keyPitchBendAmount = 41` and per-mode `mode0..3_pitchEnable = 102/109/116/123`,
  `mode0..3_pressureEnable = 103/110/117/124`.
  `0x76 = 118 = mode2_showScale`, which does **not** match a pitch-bend toggle, so
  the id/value packing in this newer revision is still open: one more toggle in a
  *different* mode will show whether the byte tracks the mode slot.

## 9. Pressure Tracking A/B — "Poly Aftertouch" emits nothing

Controlled test, same key, same mode (Mode 2 / Pro, `Enable Pressure` checked):

| `Pressure Tracking` | result |
|---|---|
| **Channel Pressure** (capture `002`) | 562 `D0` channel-pressure events, ~20/s |
| **Poly Aftertouch** (capture `008`) | **zero** `A0`, **zero** `D0`; only note on/off + 260 SysEx frames |

So on this unit/firmware, selecting Poly Aftertouch suppresses MIDI pressure
entirely rather than switching it to per-note `A0`. Only **Channel Pressure** is
usable. In MPE that is functionally equivalent (one note per channel), so per-note
pressure is still available — but the `A0` path must not be relied on.

During the hold the device streamed a `10 02` SysEx frame every ~30 ms (260 in 8 s,
byte-identical: `38 2A 13 00 04 00`). That is the device's own per-key animation
stream and is the entry point for decoding the lights.

## 10. The device must be ARMED (the real independence problem)

Controlled A/B, one continuous key hold (`015a` / `015b`):

| state | events in 8 s |
|---|---|
| Dashboard running | **174** |
| Dashboard quit 2 s later, same finger down | **0** |

And with Dashboard never running, a freshly respawned `ROLI Hardware Driver`:

| capture | result |
|---|---|
| `016` (driver auto-restarted by launchd) | heartbeat returns, `note_off` delivered |
| `017` (no Dashboard, 12 s of playing) | **23 note-ons / 23 note-offs, 210 events** |

So the keyboard **does work standalone** — the missing state was *arming*, not
software. The mechanism, as far as the evidence goes:

* The driver arms the device when it starts.
* Dashboard sends `local-devices:disconnect` on quit, which **disarms** it, and it
  stays silent afterwards.
* A plain unplug/replug does **not** re-arm it (`009`, `010`: 30 s of silence).
* Killing the driver doesn't remove it — `launchd` respawns it, and the respawn
  re-arms the device. That accident is how the standalone state was found.

The endpoint itself is a native class-compliant one (`driverOwner =
com.apple.AppleMIDIUSBDriver`, manufacturer `ROLI Ltd.`), so no ROLI driver is
needed to *move* bytes — only to *arm* the device.

**Consequence:** independence reduces to one question — what does the driver send
to arm the device? Two routes: read it out of the archived driver binary, or observe
the host→device direction. CoreMIDI cannot show another client's output, so the
binary (or a USB-level capture) is the realistic route.

## 11. Definitive: the device is silent without ROLI's software

State: LaunchAgent `com.roli.roliblocksserver` **booted out**, driver process killed,
`pgrep` = 0. CoreMIDI still lists `LUMI Keys BLOCK` (so the endpoint is the device's
own class-compliant one, not a proxy). Operator confirmed a key was held down.

Result: **0 events in 10 s** (`020`). In the same session, with the driver running
and armed, the same operator produced 23 note-ons in 12 s (`017`).

So: the LUMI Keys **does not emit MIDI until a host arms it**. It is not a
plug-and-play class-compliant controller in the usual sense — the endpoint exists and
accepts bytes, but the device's MIDI program stays dormant.

The TCP server refuses to help from outside its own session:

```
RequestBlock {uid: 13008390972498848437}
  -> Denied {uid: ..., locked: True}
```

`locked: True` was reported continuously, and `connectedViaBluetooth: True` was
reported alongside it, so the lock may be tied to the transport the driver believes
is in use rather than to USB ownership.

## 12. Where the arm message must be

The driver builds SysEx at runtime: a byte scan of the binary for `F0 00 21 10 77`
finds **zero** occurrences, so no literal arm sequence can be lifted from `.rodata`.
Two viable routes remain:

1. **Static RE of the send path** — the binary carries readable symbols
   (`BlocksClient`, `ListenToBlock`, `ConfigureBlock`, `Activate`, `Deactivate`,
   `initWithRect:options:owner:userInfo:`), so the message construction is findable
   by disassembly rather than brute force.
2. **Host→device capture** — a USB-level sniffer (Linux `usbmon` with the device
   passed through) records what the driver sends at the moment it arms; this is
   definitive and needs no disassembly.

## 13. Probe result: the 2016 deviceCommand set is not implemented

Sent correctly-framed, correctly-checksummed `deviceCommandMessage` packets
(`tools/lumi_send.py`), which the published builder and our verified checksum both
say are well formed:

| command | index | replied |
|---|---|---|
| `ping` (0x03) | 0x7D, 0x00, 0x3F | no |
| `requestTopologyMessage` (0x01) | 0x7D, 0x00, 0x3F | no |

Only the 1 Hz heartbeat and one 70-byte status frame arrived. The framing is
therefore right and the **message semantics are wrong for this device**: the LUMI
Keys / Piano M generation (firmware 1.3.9) does not answer the Blocks-v1 command
set. Falsifies the assumption that `roli_blocks_basics` can be used as-is.

Note: the 70-byte `10 10 …` frame reappears periodically in unrelated captures, so
it is a status frame, not a reply.

## 14. Working bridge: re-arm by restarting the LaunchAgent

`launchctl kickstart -k gui/$UID/com.roli.roliblocksserver` reloads the driver, the
driver re-claims the device, and MIDI flows with no Dashboard (`017`: 23 note-ons in
12 s). This is enough to arm the hardware from our own application on launch while
Tier 2 is developed — it still requires ROLI's binary, which is archived.

## 15. SOLVED — arming is `endAPIMode`, sent as a keepalive

The LUMI can be armed from userspace with no ROLI process running. Verified with
the LaunchAgent booted out and `pgrep` = 0 throughout.

**The packet** (11 bytes, payload starts at byte 6, no timestamp field):

```
F0 00 21 10 77 <idx> 01 02 00 60 F7      endAPIMode, idx = 0x7D
```

`01` = `deviceCommandMessage`, `02` = `endAPIMode`, then checksum. Send it every
~200 ms together with `ping` (`01 03 00 63`) at a slower rate.

**Why this works:** `beginAPIMode` (command `00`) puts the device into *raw touch*
mode — the 20-byte `10 02 …` SysEx frames at ~22/s, no MIDI notes. `endAPIMode`
puts it back to being an ordinary MPE controller. The driver keeps traffic flowing
because a dormant device stops streaming; "host present" is inferred from continued
Blocks traffic, not from a handshake.

**Evidence**

| capture | mode sent | result |
|---|---|---|
| `026` | `beginAPIMode` every 200 ms | device wakes, 105 raw-touch frames, **0 notes** |
| `027` | `endAPIMode` every 200 ms | note-off + note-on appear |
| `028` | `endAPIMode` every 200 ms + playing | **17 note-ons / 17 note-offs**, notes 50/52, channels 5/8, velocities 38–127 |

**Confirmed cold** (`029`): LaunchAgent booted out, `pgrep` = 0 for the whole run,
keepalive started from a silent device.

```
note_on 57   note_off 55 (2 still held at capture end)
notes     43 45 47 48 49 50 52 53 55
channels  3 4 5 6 8 9 11
velocity  7 – 127
duration  15.6 s, first note at 1.7 s
```

Raw-touch `10 02` frames dropped to **2** in this run (vs 105 under
`beginAPIMode`), confirming the two modes are genuinely different states rather
than a timing artefact. The 28 `0x30`/`0x50` 23-byte frames are the per-key
LED/animation messages that accompany each note.

**Correcting an earlier error:** the first probe frames (`022`) inserted 28 zero
bits before the message type and were therefore malformed; the checksum masked it
because it was computed over the wrong payload consistently. `re/REPORT.md` §3
documents the correct builder (`re/blocks_encode.py` now encodes it).

## 16. Open questions

1. ~~Checksum algorithm.~~ Resolved in §7: the algorithm from ROLI's ISC-licensed
   `roli_blocks_basics`, verified on 1388/1388 messages. Re-checked 2026-11-27 with
   §7's formula over every `F0 00 21 10 77` message in `captures/*.jsonl`: 2793
   messages, 0 failures.
2. What the 70-byte dump at port-open contains.
3. Where the device's current glide/slide config lives, and how to read/write it.
4. Whether LED frames are `0x50`-class messages (they did not appear without an app
   driving the lights).
5. Firmware image format and update transport (BLE MIDI per Dashboard's own text —
   does USB carry it too?).
