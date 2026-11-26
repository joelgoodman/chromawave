# RE brief — how does ROLI Hardware Driver arm a LUMI Keys?

Read-only static analysis. **Do not send anything to the hardware, do not run the
driver, do not modify files outside `re/`.** The device is in active use.

## Target

`re/rhd.bin` → `archive/ROLI Hardware Driver` (a symlink). Universal Mach-O
(x86_64 + arm64), **not stripped**: 11,890 symbols. Use the arm64 slice
(`nm -arch arm64`, `objdump --arch=arm64`). Demangled symbol list:
`re/symbols_arm64_demangled.txt`.

Version 0.7.1, build 20251014124911-8de40468.

## The problem this must solve

The LUMI Keys (identifies as `ROLI Piano M (6x3)`, firmware 1.3.9, USB
`2AF4:0E00`) emits **no MIDI at all** unless ROLI's driver is running and has
"armed" it.

Evidence:
* With the driver running: 23 note-ons in 12 s of playing.
* With the launchd agent booted out and the process killed: **0 events in 10 s
  from a confirmed key hold.** The CoreMIDI endpoint still exists (owned by
  `com.apple.AppleMIDIUSBDriver`), so the OS path is fine; the *device* is dormant.
* Restarting the agent (`launchctl kickstart -k`) re-arms it with no GUI.

Goal: identify **the exact bytes the driver sends to the device to arm it**, so a
standalone application can reproduce them without ROLI software.

## What is already known (do not re-derive)

* SysEx framing: `F0 00 21 10 77 <deviceIndex> ... <chk> F7`.
* Checksum: `c = len(payload); for b: c = (3c + b) & 0xFF; chk = c & 0x7F`,
  over bytes after the 6-byte header. Verified on 1,388 captured messages.
* Payload after the header is a **bit stream of 7-bit bytes, LSB-first**
  (`roli::BlocksProtocol::Packed7BitArrayBuilder` / `writeBits`). Observed device
  payloads begin with a 28-bit timestamp, then a 7-bit message type.
* Observed device→host message types: `0x20` (1 Hz status, only while the driver is
  attached), `0x10` (per-touch frames, ~30/s), `0x30`/`0x50` (key down/up fram), and
  `0x00`/`0x03` config writes (toggling a Dashboard checkbox produced
  `... 00 03 76 01 ...` ↔ `... 00 03 76 05 ...`).
* **Falsified:** sending the Blocks-v1 `deviceCommandMessage` (type 0x01) with
  `ping` (0x03) and `requestTopologyMessage` (0x01), destination index `0x7D`,
  `0x00` and broadcast `0x3F`, produced no acknowledgement (only the heartbeat).
  So either the destination/sequence is wrong, or arming is not a command message.
* The driver's local TCP API (`127.0.0.1:12910`) answers `RequestBlock` with
  `Denied { uid, locked: True }`, and reports `connectedViaBluetooth: True`.

## Serious hypothesis to test

`~/Library/Application Support/ROLI/ROLI Dashboard/BLOCKManagerState.xml` maps a
block UID to a **`.littlefoot` program file**:

```xml
<block uid="3921762968230795468" file=".../MusicGen.littlefoot" mode=""/>
<block uid="3643642464099691472" file="" mode=""/>
<block uid="13008390972498848437" file="" mode=""/>   <!-- the LUMI -->
```

If the LUMI's MIDI behaviour is produced by an uploaded LittleFoot program, then
"arming" = compile/upload/start a program (and on reconnect, re-upload), which would
explain all observations. Relevant symbols:

```
roli::littlefoot::LittleFootRemoteHeap<roli::BlockImplementation<roli::Detector>>::sendChanges(...)
roli::BlockImplementation<roli::Detector>::sendCommandMessage(unsigned int)
roli::BlocksProtocol::HostPacketBuilder<64>::deviceControlMessage(...)
roli::BlocksProtocol::HostPacketBuilder<64>::buildAndSendPacket<...>
roli::BlockSerialReader, roli::MIDIDeviceConnection
```

## Deliverables (write to `re/REPORT.md`)

1. The **connect/arm call graph**: which function runs when a block appears, from
   `Detector`/`Topology` detection to the first bytes written to the MIDI output.
2. For each message sent during arming: message type, fields, and the **concrete
   byte sequence** if it is constant. Distinguish "sent on every connect" from
   "sent when a program is loaded".
3. A definite answer to: **is arming a command sequence, a program upload, or both?**
4. A candidate Python reproducer sketch (`lumi_arm.py`) that would emit the sequence,
   with confidence and the evidence for it.
5. An explicit list of what could not be determined statically.

## Method notes

* Symbols are present; start with `nm`/`objdump -d` around the named functions and
  follow callers/callees. `otool -tV` also works.
* `strings` will not contain the SysEx constants: they are built at runtime
  (verified — zero occurrences of `F0 00 21 10 77` in `.rodata`).
* If Ghidra is genuinely needed, install it (`brew install --cask ghidra`, may
  require a JDK) and analyse the arm64 slice. Try native tools first; they are
  likely sufficient given the symbol table.
* Beware large inlined JUCE templates — prefer functions whose names contain
  `Block`, `LittleFoot`, `Protocol`, `MIDIDeviceConnection`.
