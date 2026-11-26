# Static analysis — how `ROLI Hardware Driver` arms the LUMI Keys / ROLI Piano M

Target: `re/rhd.bin` → `archive/ROLI Hardware Driver`, v0.7.1,
build `20251014124911-8de40468`. arm64 slice, thin copy at `re/rhd.arm64`
(produced with `lipo -thin`), not stripped.

Method: `nm`, `objdump -d` on the thin slice, a byte-peeker for constant pools
(`re/peek.py`), a symbol resolver (`re/sym.py`), and a full disassembly dump
(`re/text.txt`, 476,797 lines) for cross-referencing call sites. Nothing was
executed, no MIDI/TCP traffic was generated, the device was not touched.
**Ghidra was not needed and was not installed.**

Confidence labels used below: **[C]** certain (read directly off the instruction
stream / constant pool), **[H]** high, **[M]** medium, **[L]** low / inference.

---

## 0. Answer in one paragraph

Arming is **(c) both** — the driver does a device-control/config sequence *and*
a LittleFoot program upload on every connect — but the two halves have very
different roles and very different confidence levels.

On every connect the driver (i) opens the USB-MIDI port, (ii) sends an 11-byte
`deviceControl` **type 1 / command 1** "request topology" packet and from then
on polls the device **continuously**: `deviceControl` **command 2 + command 0**
every **200 ms**, and `deviceControl` **command 3** every **400 ms** (or
1666 ms, depending on one per-device flag; see §3.2). At the same time it
(iii) wipes the block's 7200-byte LittleFoot heap and, for any block that
declares an LED row, compiles and uploads its embedded default LED program via
**type 2** heap-delta packets, finishing with `deviceControl` **command 5**.

The part that explains every observation in the brief (device silent when the
process dies, re-armed by `launchctl kickstart`, no GUI needed, 1 Hz device
status only while the driver is attached) is the **continuous `deviceControl`
traffic** — the device behaves as if "host present" means "Blocks traffic keeps
arriving". The program upload is a genuine part of the connect sequence, but
the program it uploads contains **no MIDI code at all** (a 1113-byte LED/button
paint program with an empty `handleMessage`), so it cannot be what generates
note-ons; and for this particular model I could not prove the upload happens at
all (see §7.2).

---

## 1. Connect / arm call graph

Addresses are arm64 `__TEXT` VMAs.

```
ROLI Hardware Driver launch (launchd agent, no GUI)
│
├─ roli::PhysicalTopologySource::setActive(bool)                     0x1001337c0
│    • true  → allocate DetectorHolder, start timers, start scanning
│    • false → (detach path) for every known block:
│              roli::BlockImplementation<Detector>::sendCommandMessage(2)
│              → buildAndSendPacket<64,…>                            0x100133ae8
│
├─ roli::Detector::timerCallback()                                   0x100136710
│    for each new CoreMIDI input/output pair whose name matches
│    " BLOCK" / " Block" / "roli piano" / "airwave pedal"
│    (strings @0x1001ccd1c, 0x1001ce8c2, 0x1001ccd23, 0x1001ccd2e,
│     matched in roli::MIDIDeviceDetector::findDevices 0x100172e78;
│     port opened in roli::MIDIDeviceDetector::openDevice 0x1001722e0):
│
│    └─ new roli::ConnectedDeviceGroup<Detector>   (vtable 0x10020ac78)
│         ├─ ConnectedDeviceGroup::initialiseSerialReader()          0x10013b7e0
│         │     creates roli::BlockSerialReader, 10 ms juce::Timer
│         │     (→ legacy probe, see §3.5)
│         ├─ startTimer(200 ms)          [period stored at group+0x20]
│         └─ ConnectedDeviceGroup::sendTopologyRequest()             0x10013b938
│               sends  F0 00 21 10 77 00 01 01 00 5D F7
│
├─ roli::ConnectedDeviceGroup<Detector>::timerCallback()  every 200 ms 0x10013ed14
│    • if now > lastTopology+30 s  and now > lastReq+1 s and retries ≤ 3
│         → sendTopologyRequest()                (F0 00 21 10 77 00 01 01 00 5D F7)
│    • drop devices not heard from for 6 s
│    • for every live device:  deviceControl(2) then deviceControl(0)
│         @0x10013efb8 → F0 00 21 10 77 <idx> 01 02 00 60 F7
│         @0x10013f068 → F0 00 21 10 77 <idx> 01 00 00 5A F7
│
├─ device → host SysEx  →
│  roli::MIDIDeviceConnection::handleIncomingMidiMessage             0x100173cec
│  roli::ConnectedDeviceGroup<Detector>::handleAsyncUpdate           0x10013c434
│      (validates checksum, skips 28-bit field + 7-bit type,
│       jump-table @0x1001cf65e → type 1 handleTopology, 0x10/0x12 touch,
│       0x20 status, 0x28 device-list, 0x30 key down/up, …)
│    ├─ HostPacketDecoder<…>::handleTopology                         0x10014c790
│    │     └─ Detector::handleDevicesUpdated                         0x100140514
│    └─ (type 0x28 = per-device record list)
│         ConnectedDeviceGroup<Detector>::updateApiPing(uid)         0x10014e9b8
│              (device-present event; resets the topology retry counter)
│              ├─ existing block  → BlockImplementation::markReconnected
│              └─ new device      → operator new(0x5760) BlockImplementation,
│                                   then BlockImplementation::markReconnected
│                                   0x1001503ec   (both paths)
│
├─ roli::BlockImplementation<Detector>::markReconnected(DeviceInfo&) 0x1001503ec
│    • bzero(this+0x3a50, 0x1c20)        ← wipes the whole 7200-byte
│                                          LittleFoot heap image
│    • heap dirty flag (this+0x5674 / heap+0x546c) = 1
│    • LittleFootRemoteHeap::resetDeviceStateToUnknown()             0x10015062c
│    • vtable[+0xc0] = setProgram(unique_ptr<Block::Program>{nullptr},
│                                 persistency = 0)                  0x100152734
│        └─ null path @0x100152e54: bzero(heap, 7200); heap->dirty = 1
│    • start a 500 ms timer (see §3.4 → installs the default LED program)
│
├─ roli::PhysicalTopologySource::DetectorHolder::handleTimerTick()    0x1001344b4
│  (33 ms timer, gated on "topology source has no own service timer")
│    for every block:
│      ├─ LittleFootRemoteHeap::sendChanges(block+0x208, block, false) 0x1001348d8
│      │     (type 2 heap-delta packets, only if dirty)
│      └─ if now - block->lastHb > (block->[0x5720] ? 400 ms : 1666 ms)
│             block->lastHb = now
│             BlockImplementation::sendCommandMessage(3)  @0x100134724
│             → F0 00 21 10 77 <idx> 01 03 00 63 F7
│
└─ output path (all of the above):
   BlockImplementation::sendMessage(void*, size_t)                   0x1001585c0
     → MIDIDeviceConnection::sendMessageToDevice(void*, size_t)      0x100173c10
       → [connection+0x38]->vtable[+0x10]  (juce::MidiOutput::sendMessageNow)
         bytes are written **unmodified** — no further framing/escaping.
```

Note on the vtable offsets used above (verified by dumping
`__ZTVN4roli19BlockImplementationINS_8DetectorEEE` @0x10020af38; an object's
vptr is the address point 0x10020af48):

| vptr offset | slot index | function |
|---|---|---|
| `+0xc0` | 26 | `BlockImplementation::setProgram(unique_ptr<Program>, ProgramPersistency)` @0x100152734 |
| `+0xc8` | 27 | `BlockImplementation::getProgram()` @0x1001540d8 |
| `+0xf8` | 33 | `BlockImplementation::setDataBits(uint,uint,uint)` @0x100154770 |

---

## 2. Wire format of a host→device message [C]

Reconstructed from the builder itself, not from captures.

```
F0 00 21 10 77 <idx&0x7F>   <payload, 7-bit-per-byte packed>   <chk>  F7
 \________________________/ \______________________________/  \___/
        6-byte header              bit stream, LSB first        1+1
```

* **Bit packing** — `HostPacketBuilder<N>` keeps `byteIndex` at `+N` and
  `bitOffset` at `+N+4`. `deviceControlMessage` @0x100135794 and the inline
  `writeBits` in `buildAndSendPacket` @0x1001355f8 implement: accumulate bits
  LSB-first into a byte; when 7 bits are full, advance to the next byte
  ("7 bits per byte", i.e. one spare bit per byte, MIDI-safe). A partially
  filled final byte is still counted.
* **Initial state** — `buildAndSendPacket` does
  `ldr d0,[0x1001cf2c0]; str d0,[sp,#0x40]`, and that 8-byte constant is
  `(6, 0)` → the payload starts at byte 6, right after the header. **Host→device
  messages have no timestamp/28-bit prefix.**
* **Checksum** — `c = len(payload)`, then `for b in payload: c = (3*c + b) & 0xFF`,
  `chk = c & 0x7F` (@0x100135690-0x1001356b8 in the control path;
  identical code in `sendChanges` @0x1001353d0 and in
  `sendTopologyRequest` @0x10013b9f0). I re-verified this same algorithm
  against all 4,257 messages in `captures/*.jsonl` (device→host) — 100% match.

---

## 3. Every message the driver sends during arming

### 3.1 Host message-type space (enumerated exhaustively)

I located **every** site in the binary that constructs the `F0 00 21 10 77`
header (all `movk wN,#0x1021` immediates, 29 sites) and decoded the first
payload field of each. The host→device type space is:

| type (7-bit) | sub-field | meaning | builder | address |
|---|---|---|---|---|
| **0x01** | 9-bit **command** | device control — cmd 0,1,2,3,5 seen (§3.2) | `HostPacketBuilder<64>::deviceControlMessage` | 0x100135794 |
| **0x02** | — | LittleFoot heap delta (address/length/data) | inline in `sendChanges` | 0x1001348d8 |
| **0x10** | 4-bit **sub-op** | config: `0` = set local config value, `2` = request factory config sync | `setLocalConfigValue` / `requestFactoryConfigSync` | 0x100154bf4 / 0x10015634c |
| **0x20** | — | set block name (string follows) | `setName` | 0x100157560 |

(`factoryReset` 0x1001565b4 and `blockReset` 0x1001567e0` build packets with
literal tails at odd offsets — likely a separate control/erase framing. Not
relevant to connect; not decoded.)

### 3.2 The `deviceControl` family (type 0x01) — this is the "arming" traffic

`deviceControlMessage(cmd)` writes exactly two fields:
`writeBits(7, 1)` then `writeBits(9, cmd)`. Because only ≤2 of the 9 bits
reach a third byte for the values used, every one of these messages is
**11 bytes**:

| command | where it is sent | byte sequence (idx = device index) | cadence |
|---|---|---|---|
| **1** request topology | `ConnectedDeviceGroup::sendTopologyRequest` @0x10013b938 (called from `Detector::timerCallback` @0x100136c4c **and** from the group timer retry logic) | `F0 00 21 10 77 00 01 01 00 5D F7` (index forced to **0x00** here — `strh 0x0077,[sp+4]`) | once at open, then repeated at 1 s intervals while its retry counter (`group+0x118`) is ≤ 3, then every 30 s |
| **2** | `ConnectedDeviceGroup::timerCallback` @0x10013efb8; also `PhysicalTopologySource::setActive(false)` @0x100133ae8 for every block | `F0 00 21 10 77 <idx> 01 02 00 60 F7` | every 200 ms (group timer); once per block on deactivate |
| **3** heartbeat | `DetectorHolder::handleTimerTick` @0x100134724 | `F0 00 21 10 77 <idx> 01 03 00 63 F7` | every **1666 ms** when `block[0x5720] == 0`, every **400 ms** when it is non-zero (`csel` @0x1001346d4: flag==0 → −1666, else −400). The flag is `DeviceInfo[0x68]` copied by `updateDeviceInfo` @0x100140acc; its meaning is not named anywhere in the binary |
| **0** | `ConnectedDeviceGroup::timerCallback` @0x10013f068 | `F0 00 21 10 77 <idx> 01 00 00 5A F7` | every 200 ms, immediately after command 2 |
| **5** | `BlockImplementation::timerCallback` @0x10015897c, only when `block[0x58]==1` after the uploaded program's heap checksum has been confirmed by the device | `F0 00 21 10 77 <idx> 01 05 00 69 F7` | once per successful program load |

`<idx>` = `block[0x5738] & 0x7F` (= `DeviceInfo[8]`, the device's index inside
its group; the captured LUMI reports **0x7D** in the same position of its own
outgoing packets).

Worked example, heartbeat for the LUMI (idx 0x7D):

```
F0 00 21 10 77 7D   header
01                  type 7 bits = 1   (device control)
03                  cmd low 7 bits = 3
00                  cmd high 2 bits = 0 (2 bits set, byte counted)
63                  checksum: c=3 → 3*3+1=10 → 3*10+3=33 → 3*33+0=99 = 0x63
F7
```

### 3.3 The LittleFoot heap path (type 0x02)

`LittleFootRemoteHeap<BlockImplementation<Detector>>::sendChanges` @0x1001348d8
builds `HostPacketBuilder<200>` packets (200-byte builders → payloads of up to
190 7-bit bytes) containing:

```
F0 00 21 10 77 <idx>   02   <segment ops…>   <chk> F7
                       ^ type 7 bits = 2
```

segment ops (stride 12 bytes in the host-side map at `heap+0xdc`):
`{u32 address, u32 length, u8 kind1, u8 kind2}` →
`skipBytes(len)` (0x100135940) for unchanged ranges,
`setMultipleBytes(byte,prevByte,count)` (0x100135f78) for constant runs,
`setMultipleBytes(ptr,count)` (0x100135cdc) for real data.

The final field before the checksum is `writeBits(3, 1)` @0x1001352e4.
`sendChanges` is called from `DetectorHolder::handleTimerTick` @0x100134680 on
every tick (33 ms) but only emits packets when the heap is dirty.

Heap size for this block type: **7200 bytes (`0x1c20`)**, from
`BlockDataSheet::initialiseForRoliPiano` @0x10013ad14 (`str w8,[x19,#0x40]`
with `w8 = 0x1c20`) — that data sheet is also where the literal string
`"ROLI Piano M (6x3)"` @0x1001ccdbe comes from.

### 3.4 The program upload that happens on every connect [H]

1. `markReconnected` zeroes the 7200-byte heap image and calls
   `setProgram(nullptr, 0)`; the null branch of `setProgram` @0x100152e54
   `bzero`s the same 7200 bytes again and marks the heap dirty → the driver
   first pushes **7200 bytes of zeros** to the device as type-2 packets.
2. `markReconnected` then starts a 500 ms timer (0x100150518-0x100150538).
   That timer is `LEDRowImplementation::timerCallback` @0x10016f060:
   ```
   stopTimer();
   if (block->getProgram() != nullptr) {  vtable+0xc8
        push LED colours via setDataBits() for 15 LEDs + 10 buttons;  vtable+0xf8
   } else {
        p = new DefaultLEDGridProgram(block);            // 16-byte object,
                                                          // vtable 0x10020b510
        block->setProgram(unique_ptr(p), persistency 0); vtable+0xc0
   }
   ```
3. `setProgram` @0x100152734 compiles a real LittleFoot program with the
   in-binary compiler (`SyntaxTreeBuilder::parseCode` @0x10015ab9c,
   `CodeGenerator`) and writes the resulting bytecode into the heap, then calls
   `sendChanges` twice.
4. The source that gets compiled is the embedded string at **0x1001cd3b2**
   (1113 bytes, dumped verbatim — see appendix). It is a pure LED program:
   `#heapsize: 128`, `getColour/getButtonColour/getLEDColour`, `repaint()`
   painting 15 pixels + 10 button colours, and `void handleMessage(int,int) {}`
   — **no `sendMIDI`, no `sendNoteOn`, no `setUseDefaultKeyHandler`**.
5. When the device echoes back a matching heap checksum,
   `BlockImplementation::timerCallback` @0x100158720 stops its timer and sends
   **`deviceControl(5)`** — the "program loaded / start" message.

This path exists in the binary and is triggered from the connect sequence. It
is gated on the block declaring an LED row: `getLEDRow()` @0x100152338 lazily
creates the `LEDRowImplementation` iff `block[0x1a4] >= 1`, and
`LEDRowImplementation::getNumLEDs` @0x10016eee4 returns `block[0x1a4]` while
`setLEDColour` @0x10016ef00 rejects index > 0xE (15 LEDs) — i.e. the LED row is
15 pixels wide, matching the default program.

**I could not prove that the ROLI Piano M block sets `block[0x1a4] >= 1`**
(see §7.2). What I *can* prove for this model:

* the data sheet called for this block is `BlockDataSheet::initialiseForRoliPiano`
  (heap 7200 @0x10013ad14; the string `"ROLI Piano M (6x3)"` sits in the same
  block-name table);
* that data sheet adds **6** control buttons (two `addButtons` calls:
  `addButtons<5 functions>` @0x10013a8c8 and `addButtons<1 function>`
  @0x10013a934), not the 10 the default LED program paints — so the "paints 10
  buttons" argument I originally used does **not** confirm an LED row.

So treat the program upload as **[M]**: wired into connect, certain for some
block models, unproven for this one. The heap *wipe* (steps 1) is **[C]** on
every connect regardless.

The program is *not* a MIDI program, and it is *not* the LUMI's `.littlefoot`
file: `~/Library/.../BLOCKManagerState.xml` has `file=""` for this UID, and the
only embedded LittleFoot source in the whole binary is the one above
(`#heapsize` occurs exactly once in `.rodata`).

### 3.5 Legacy probe (no type byte; different header)

`BlockSerialReader::timerCallback` @0x10013be3c sends a **7-byte** message

```
F0 00 21 10 78 3F F7
```

every 300 ms until the device answers with a version string.
`BlockSerialReader::handleIncomingMidiMessage` @0x10013bcbc accepts only
`F0 00 21 10 78 …` (`eor …, #0x78` at 0x10013bd48) and then scans for a
`"…:…:…:"` version pattern. This is the deprecated pre-Blocks-v1 protocol; the
LUMI never answers it in any capture, so in practice this probe repeats every
300 ms for as long as the driver runs. `DepreciatedVersionReader` @0x10017163c
is a second, similar legacy path.

### 3.6 Sent only on demand (never on connect) [C]

No direct callers exist in the binary for any of these — they are reachable
only through the Block vtable from `RHDServerSession` request handlers, i.e.
only when the Dashboard / local TCP API asks:

* `setLocalConfigValue` (`0x10`/sub 0) — e.g. writing "MIDI Mode",
  "Active Mode", "Slide CC", "Pitch Bend Range", …
* `requestFactoryConfigSync` (`0x10`/sub 2)
* `factoryReset`, `blockReset`, `setName` (`0x20`)
* `sendFirmwareUpdatePacket`, `saveProgramAsDefault`, `resetProgramToDefault`

Config item name strings confirm the device exposes exactly the kind of
switches the captures showed (`"Active Mode"`, `"Mode 1"…"Mode 4"`,
`"MIDI Settings"`, `"MIDI Mode"` with values `"Multi Channel"` / `"MPE"` /
`"Single Channel"`, `"Pitch Bend Range"`, `"MPE Zone"`, `"Slide CC"`,
`"Keybed State"`, …) — all in the string table at 0x1001ccd50-0x1001cd200.
None of them is written automatically during connect.

---

## 4. Verdict on the hypotheses

**(a) deviceCommand/config sequence — YES, certain, and this is the continuous part.**
**(b) LittleFoot program upload — YES in the code path, but not proven for this model.**
**(c) both — that is the answer**, with the qualification that only (a) is
*continuous*, only (a) can explain "silent the moment the process dies", and
(b) is conditional on the block declaring an LED row.

Reasoning, in decreasing order of confidence:

1. **[C]** The only *periodic* host→device traffic in the binary is
   `deviceControl` 3 (400/1666 ms), `deviceControl` 2+0 (200 ms) and the legacy
   `F0 00 21 10 78 3F F7` probe (300 ms). Nothing else repeats.
   The LittleFoot heap path (type 2) is event-driven and quiet once synced.
2. **[C]** The device goes completely silent after the driver dies — including
   its 1 Hz `0x20` status message (`captures/019_truly_no_roli`,
   `020_standalone_hold`: 0 events in 30 s / 10 s; `016_no_roli_processes_holding`
   shows the touch stream stopping ~0.6 s after the kill while the 1 Hz status
   lingers). A device that stops talking *and* stops emitting MIDI within a
   second of the last host packet is behaving like a watchdog timeout.
3. **[H]** `setActive(false)` (graceful shutdown) sends `deviceControl(2)` to
   every block — a "detach/goodbye" message. A `kickstart -k` restart re-runs
   `setActive(true)` + the whole handshake, which is exactly "re-arms it with
   no GUI".
4. **[H]** The *only* LittleFoot program the driver can upload for this block
   is the embedded LED program (§3.4), and it cannot generate MIDI: its body is
   15 LED paints plus an empty `handleMessage`. If the device's MIDI came from
   a LittleFoot program, the driver would have to upload a program containing
   `sendNoteOn`/`sendMIDI` — it never does for this block (no `.littlefoot`
   file configured, and the only embedded source in the whole binary is the LED
   one).
5. **[M]** Consequence: the MIDI-producing agent lives in the device firmware
   and is gated on "a Blocks host is attached". The driver establishes and then
   *keeps* that state alive with the control traffic of §3.2.

If you only want one message to test, test `deviceControl(3)` at 400 ms; if the
device needs a handshake first, precede it with `deviceControl(1)` at index
0x00. The 200 ms `2`+`0` pair is the third thing to add.

---

## 5. Why the earlier falsification attempt was inconclusive

The brief says the probe sent `deviceCommandMessage` (type `0x01`) with `ping`
(`0x03`) and `requestTopologyMessage` (`0x01`) to indices `0x7D`, `0x00` and
broadcast `0x3F`, and got no acknowledgement.

From the capture `captures/022_ping_reply.jsonl` the transmitted frame was

```
F0 00 21 10 77 7D 00 00 00 00 01 03 00 5F F7
                 ^^^^^^^^^^^ ^^^^^^^^
                 not present in the driver's message
```

while the driver's actual packet (`buildAndSendPacket`, §2) is

```
F0 00 21 10 77 7D 01 03 00 63 F7
```

So two problems:

1. **The probe had four extra zero bytes** (a device-style 28-bit field) before
   the type. The driver never writes such a prefix on host→device messages
   (builder starts at byte 6 = `(6,0)` constant @0x1001cf2c0). With the prefix
   the first 7-bit field is `0x00`, not `0x01` — so the device would have parsed
   it as a well-formed message of type 0, not as a device-control message. (Its
   checksum `0x5F` *is* correct for that 7-byte payload, i.e. the frame was
   internally consistent, just not what the driver sends.)
2. **`deviceControl(3)` is never acknowledged anyway.** It is fire-and-forget:
   even the real driver gets nothing back for it (see `captures/003`, `011`,
   `024` — the only inbound traffic is the 1 Hz `0x20` status). "No reply" is
   therefore not evidence of failure; the correct test is "does the keybed
   start producing MIDI".

---

## 6. Reproducer sketch

`re/lumi_arm.py` (dry-run by default; it prints, and never sends, unless you
pass `--send`). Encoder verified against the disassembly and against all 4,257
captured messages. Skeleton:

```python
def build(device_index, fields):
    buf = bytearray([0xF0,0x00,0x21,0x10,0x77, device_index & 0x7F])
    bitoff = 0
    for nbits, value in fields:                     # 7-bit-per-byte, LSB first
        done = 0
        while done < nbits:
            if bitoff == 0 and (nbits - done) <= 6:
                buf.append((value >> done) & 0x7F); bitoff = nbits - done; break
            take = min(nbits - done, 7 - bitoff)
            if bitoff == 0: buf.append(0)
            buf[-1] |= ((value >> done) & ((1 << take) - 1)) << bitoff
            done += take; bitoff += take
            if bitoff == 7: bitoff = 0
    payload = bytes(buf[6:])
    c = len(payload)
    for b in payload: c = (3*c + b) & 0xFF
    buf += bytes([c & 0x7F, 0xF7])
    return bytes(buf)

ctrl = lambda idx, cmd: build(idx, [(7, 0x01), (9, cmd)])

# t=0        : ctrl(0x00, 1)   topology request  F0 00 21 10 77 00 01 01 00 5D F7
# every 1 s x3 (then 30 s): ctrl(0x00, 1)
# every 200 ms: ctrl(idx, 2) then ctrl(idx, 0)
# every 400 ms: ctrl(idx, 3)   heartbeat        F0 00 21 10 77 7D 01 03 00 63 F7
```

Notes for whoever tests this:

* Keep the CoreMIDI **output** port open and *also* open the device's input
  port — the driver's `MIDIDeviceConnection` is bidirectional and
  `ConnectedDeviceGroup` is created from an input/output *pair*.
* `idx` = the byte the device itself puts at offset 5 of its own messages
  (`0x7D` in every capture). The driver uses `0x00` for the topology request
  and `block[0x5738]` for everything else.
* Do not resend `deviceControl(5)` by hand: it is only meaningful after a
  program checksum handshake.
* Expect **no replies** to any of these; success = normal MIDI note-ons appear
  on the device's CoreMIDI source.

---

## 7. What could not be determined statically

1. **Which single message is the "wake" condition.** [M] The device's own
   state machine is in firmware. All I can show is what the host sends and when.
   Candidates: control 3 (heartbeat, only periodic message), control 2/0
   (200 ms poll pair), or simply "any Blocks traffic". The capture set is
   ambiguous: `016` shows the touch stream stopping ~0.6 s after the driver was
   killed while the 1 Hz status continued for 8 s; `019`/`020` (later) show
   complete silence; `023` shows that a TCP "activate" request did *not* wake
   the device. So the device's timeout is somewhere between ~0.6 s and tens of
   seconds and its exact trigger is not observable host-side.
2. **Whether the ROLI Piano M block declares an LED row** (and therefore
   whether the embedded LED program is uploaded to *this* device at all).
   `getLEDRow()` @0x100152338 gates on `block[0x1a4] >= 1`, but I could not find
   a literal store of that field — it is set by the inlined `BlockImplementation`
   constructor in `updateApiPing` via vectorised data-sheet copies. The only
   circumstantial evidence is the data sheet's own button count, which is **6**
   (`addButtons<5>` @0x10013a8c8 + `addButtons<1>` @0x10013a934), *not* the 10
   that the default LED program paints — so the circumstantial evidence is
   actually neutral-to-negative.
3. **The exact semantics of `deviceControl` 0, 1, 2, 3, 5.** [H] for 1
   (topology: it precedes `handleTopology` and is retried until a topology
   arrives) and 2 (sent at deactivate). 0/3/5 are inferred from context
   (poll / heartbeat / program-started). There is no enum or string in the
   binary naming them.
4. **The 200 ms group-timer payload semantics** — command 2 and 0 are sent
   back-to-back every 200 ms to every device; whether one of them is a
   "keep alive" and the other a "status poll" cannot be told from the host side.
5. **`factoryReset` / `blockReset` framing** (`strh 0x1411` / `0x1512` at odd
   buffer offsets) — not decoded; not part of the connect path.
6. **Meaning of the flag that selects 400 ms vs 1666 ms.** The flag is
   `block[0x5720]`, copied from `DeviceInfo[0x68]`. Nothing in the binary names
   it. Whichever way it is set on this device, a hand-rolled armer can simply
   use 400 ms (the faster branch) and cover both cases.
7. **Whether `deviceControl(5)` is required before the device produces MIDI.**
   It is only sent after a successful program load, and the program load is
   asynchronous (500 ms timer + checksum round trip), so a hand-rolled armer
   that skips the program upload will never send command 5 either. Whether
   that matters is untestable without the device.

---

## 8. Evidence appendix

### 8.1 Key functions (arm64)

| address | symbol | what I saw |
|---|---|---|
| 0x1001337c0 | `roli::PhysicalTopologySource::setActive(bool)` | activate path allocates the DetectorHolder and starts timers; **deactivate** path (0x100133960…) loops over blocks and calls `buildAndSendPacket` with `w1=2` at 0x100133ae8 |
| 0x1001344b4 | `PhysicalTopologySource::DetectorHolder::handleTimerTick()` | calls `sendChanges(block+0x208, block, 0)` @0x100134680, then if `now - block[0x5698] > (block[0x5720] ? 400 : 1666)` calls `sendCommandMessage(3)` @0x100134724 |
| 0x1001348d8 | `littlefoot::LittleFootRemoteHeap<…>::sendChanges(block&, bool)` | writes header bytes one by one (0x100134ee8: `#0xf0`, `#0x21`, `#0x10`, `#0x77`, idx), then `writeBits(7,2)` @0x100134f6c, then segment ops, then `writeBits(3,1)` @0x1001352e4, then the `(3c+b)&0x7F` checksum @0x1001353d0 and `0xF7` |
| 0x1001355f8 | `BlockImplementation<Detector>::buildAndSendPacket<64, lambda>` | `0x5738`=device index; header `0x102100f0`+`0x77`; builder init `(6,0)` from 0x1001cf2c0; calls `deviceControlMessage`; checksum; `0xF7`; then `listener->vtable[+0x10](buf,len)` |
| 0x100135794 | `HostPacketBuilder<64>::deviceControlMessage(IntegerWithBitSize<9>)` | `writeBits(7,1)` then `writeBits(9,arg)`; capacity check `bits+30 <= 0x1c0` (64×7) |
| 0x100136710 | `roli::Detector::timerCallback()` | creates `ConnectedDeviceGroup` (vtable 0x10020ac78) for each matched MIDI pair; `initialiseSerialReader` @0x10013b7e0; timer period **200** @0x100136c24; `sendTopologyRequest` @0x100136c4c |
| 0x10013b7e0 | `ConnectedDeviceGroup::initialiseSerialReader()` | creates `BlockSerialReader`, 10 ms timer, registers as `MIDIDeviceConnection::Listener` |
| 0x10013b938 | `ConnectedDeviceGroup::sendTopologyRequest()` | increments retry counter; `strh 0x0077` → index 0; `deviceControlMessage(1)`; sends via `[this+0x88]->vtable[+0x10]` |
| 0x10013bcbc | `BlockSerialReader::handleIncomingMidiMessage` | only accepts `F0 00 21 10 **78**` (`eor#0x78` @0x10013bd48) |
| 0x10013be3c | `BlockSerialReader::timerCallback` | builds and sends `F0 00 21 10 78 3F F7` (`0xF73F7810` / `0x102100F0` immediates), 300 ms |
| 0x10013c434 | `ConnectedDeviceGroup::handleAsyncUpdate` | inbound dispatcher: checksum, 28-bit field, type; jump table @0x1001cf65e; types 1,2,3,4,5,6,7,0x10-0x15,0x18,0x20,0x21,0x30 |
| 0x10013ed14 | `ConnectedDeviceGroup::timerCallback()` | topology re-request after 30 s / 1 s retries (≤3); device timeout 6000 ms; per device `deviceControlMessage(2)` @0x10013efb8 and `(0)` @0x10013f068 |
| 0x10014086c | `BlockImplementation::updateDeviceInfo(DeviceInfo&)` | copies `DeviceInfo[8]`→`block[0x5738]` (index), `DeviceInfo[0x68]`→`block[0x5720]`, `DeviceInfo[0x60]`→`block[0x5728]` |
| 0x10014e9b8 | `ConnectedDeviceGroup::updateApiPing(uid)` | device-present handler; allocates `BlockImplementation` (0x5760 bytes, @0x10014ec38) or reuses; calls `markReconnected` @0x10014ec20 / 0x10014f6e0 |
| 0x1001503ec | `BlockImplementation::markReconnected(DeviceInfo&)` | `bzero(this+0x3a50, 0x1c20)` @0x100150478; heap dirty @0x100150484; `resetDeviceStateToUnknown` @0x10015048c; `vtable[+0xc0]` = `setProgram(nullptr,0)` @0x1001504b0; starts 500 ms timer @0x100150518 |
| 0x10015062c | `LittleFootRemoteHeap::resetDeviceStateToUnknown()` | heap dirty = 1; frees segment map; `memset_pattern16` of the 2×7200-byte device shadow with `0x0100` |
| 0x100152734 | `BlockImplementation::setProgram(unique_ptr<Program>, ProgramPersistency)` | compiles with the in-binary LittleFoot compiler, writes bytecode into the heap, `sendChanges` ×2; null branch @0x100152e54 = `bzero(heap,7200)` + dirty |
| 0x100154bf4 | `setLocalConfigValue(index,value)` | byte 6 = `0x10`, `writeBits(4,0)`, `writeBits(8,index)`, … |
| 0x10015634c | `requestFactoryConfigSync()` | byte 6 = `0x10`, `writeBits(4,2)` |
| 0x100157560 | `setName(String&)` | byte 6 = `0x20`, then the UTF-8 name |
| 0x1001585c0 | `BlockImplementation::sendMessage(void*,size_t)` | resolves the owning group → `[conn+0x38]->vtable[+0x10](ptr,len)` |
| 0x100158720 | `BlockImplementation::timerCallback()` | program-verify state machine; on checksum match: `stopTimer()`, if `this[0x58]==1` → `sendCommandMessage(5)` @0x10015897c, then notifies `ProgramLoadedListener`s |
| 0x10016f060 | `LEDRowImplementation::timerCallback()` | if `getProgram()==nullptr` → `new DefaultLEDGridProgram` + `setProgram(...)` vtable+0xc0 @0x10016f15c |
| 0x10016f200 | `…DefaultLEDGridProgram::getLittleFootProgram()` | returns the juce::String built from the UTF-8 source @0x1001cd3b2 |
| 0x100172e78 | `MIDIDeviceDetector::findDevices()` | name filter `" BLOCK"`, `" Block"`, `"roli piano"`, `"airwave pedal"` |
| 0x100173c10 | `MIDIDeviceConnection::sendMessageToDevice()` | `[this+0x38]` = juce::MidiOutput-ish; `vtable[+0x10](data,size)` |
| 0x10013a778 | `BlockDataSheet::initialiseForRoliPiano(Block::Type)` | heap size 0x1c20 @0x10013ad14; 6 control buttons via `addButtons<5>` @0x10013a8c8 + `addButtons<1>` @0x10013a934; port/button name strings |
| 0x1001cf2c0 | `.rodata` constant | `06 00 00 00 00 00 00 00` = builder init `(byteIndex 6, bitOffset 0)` |

### 8.2 Embedded default LittleFoot program (verbatim, @0x1001cd3b2, 1113 bytes)

```
                #heapsize: 128

                int getColour (int bitIndex)
                {
                    return makeARGB (255,
                                     getHeapBits (bitIndex,      5) << 3,
                                     getHeapBits (bitIndex + 5,  6) << 2,
                                     getHeapBits (bitIndex + 11, 5) << 3);
                }

                int getButtonColour (int index)
                {
                    return getColour (16 * index);
                }

                int getLEDColour (int index)
                {
                    if (getHeapInt (50))
                        return getColour (50 * 8);

                    return getColour (20 * 8 + 16 * index);
                }

                void repaint()
                {
                    for (int x = 0; x < 15; ++x)
                        fillPixel (getLEDColour (x), x, 0);

                    for (int i = 0; i < 10; ++i)
                        fillPixel (getButtonColour (i), i, 1);
                }

                void handleMessage (int p1, int p2) {}
```

### 8.3 LittleFoot built-ins present in the binary (proves the device *can* send MIDI from a program — the driver just never does for this block)

`sendMIDI/vi`, `sendMIDI/vii`, `sendMIDI/viii`, `sendNoteOn/viii`,
`sendNoteOff/viii`, `sendAftertouch/viii`, `sendCC/viii`,
`sendPitchBend/vii`, `sendPitchBend/viii`, `sendChannelPressure/vii`,
`setUseDefaultKeyHandler/vb`, `handleTouchAsSeaboard/vi`,
`localHasMIDIOutPort/b`, `assignChannel/ii`, `useMPEDuplicateFilter/vb`, …
(string table @0x1001cc700-0x1001ccd10)

### 8.4 Reproduce this analysis

```
cd re
nm -arch arm64 -n rhd.bin > symbols_raw.txt
objdump --no-show-raw-insn -d rhd.arm64 > text.txt
python3 fn.py 0x1001355f8 0x100135794      # sendCommandMessage / packet builder
python3 fn.py 0x10013ed14 0x10013f200      # group timer (200 ms poll)
python3 fn.py 0x1001503ec 0x10015062c      # markReconnected
python3 peek.py 0x1001cf2c0 16             # builder init constant
python3 blocks_encode.py                   # exact bytes for every control message
python3 lumi_arm.py                        # dry-run reproducer
```
