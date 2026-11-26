# Open questions

Nothing here may be answered by guessing, and none of it may be papered over with a
default value in code. Resolve by capture or by documented vendor source, then move
the answer into `docs/PROTOCOL.md` or `docs/EXPRESSION-MODEL.md` and delete the row.

| # | question | blocks | plan |
|---|---|---|---|
| 1 | **LUMI config writes.** Address `0x76` does not match ROLI's published `modeN_pitchEnable` IDs, and the value toggles as `0x01`/`0x05` (bit `0x04`). Is the ID per-mode, and how are multi-byte values packed? | setting bend/pressure/scale from our app; parity with Dashboard | toggle one setting per mode, diff SysEx; write `docs/CONFIG-PROTOCOL.md` |
| 2 | **LUMI LED frames.** `0x30` on key-down, `0x50` on key-up (23 bytes), `10 02` animation frames at ~22 Hz (20 bytes). What are the fields, and can a host set arbitrary per-key colours without an animation fighting it? | "light up keys" feature | decode existing captures; only then a single controlled write |
| 3 | **Unit / firmware variance.** Everything measured is one unit on firmware 1.3.9. Do older/newer revisions need a different arming sequence or emit a different message set? | release to other users | capture on a second unit or from a user report |
| 4 | **BLE MIDI on the LUMI.** Advertising names `connectedViaBluetooth` in the driver feed. Does BLE MIDI work without arming, and is it a better primary transport? | transport choice, mobile support | pair and capture |
| 5 | **Kontrol S49 Mk3.** Must it be in MIDI mode before sending plain MIDI? Does NI's host agent claim it? Is release velocity sent? Is the Light Guide writable at all? | WP-6 | capture on arrival |
| 6 | **Orchid clock stall.** With clock source = External via USB and no clock arriving, it sounded locally but emitted no MIDI. Real, or coincidence with the operator starting to play? | Orchid reliability | controlled retest: external clock, no clock, play |
| 7 | **Orchid channels 2 and 4.** Bass and drum content unverified. | WP-7 | capture while engaging bass and drum mode |
| 8 | **Capability auto-discovery.** How much can be inferred at runtime (pressure type, number of parts) rather than requiring a profile file? | scaling past three devices | revisit after three profiles exist |
