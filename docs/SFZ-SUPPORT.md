# SFZ support

Owner: WP-11 (sound engine) · Decision: [ADR 002](adr/002-sound-engine.md) · Status:
**parser, opcode translation and WAV loading implemented**:
`engine/include/chromawave/engine/sfz.hpp` (`load`, `resolveSamples`) and
`engine/include/chromawave/engine/sample.hpp` (`decodeWav`); tests in
`engine/tests/test_engine.cpp`. FLAC and Ogg Vorbis decoding are not implemented yet.

The engine does not embed an SFZ player. A loader (the "bridge") parses `.sfz` files and
translates the subset below into the engine's own instrument model. This file is
the contract for that subset. "Plays SFZ" in any user-facing text means "plays what this
file lists".

**Source of truth for SFZ semantics:** the SFZ format reference at
<https://sfzformat.com>, read 2026-11-27. Each opcode's page is
`https://sfzformat.com/opcodes/<name>/` and each header's page is
`https://sfzformat.com/headers/<name>/`.
Where players disagree, the reference says so. Our choice is recorded in the
"divergences" table below, and any choice not backed by the reference is marked
**(ours)**.

## 1. File syntax

| rule | behaviour | basis |
|---|---|---|
| Opcodes are `name=value`, separated by whitespace, no spaces around `=` | supported | /headers/region/ |
| Comments: `//` to end of line, and `/* … */` blocks (may span lines) | both supported. A comment also ends an opcode value mid-line. An unterminated block comment is a load error with `file:line`. `#` starts a directive, never a comment | the reference shows only `//` (examples on /tutorials/basics/ and opcode pages). The block form follows sfizz's parser (`Parser::getCommentType`, `Parser::skipComment`, `Parser::extractToEol` in `src/sfizz/parser/Parser.cpp`) so that files written for sfizz load |
| Header hierarchy: `<control>` → `<global>` → `<master>` → `<group>` → `<region>` | supported. A setting at a lower level overrides the one above it. Each header stays active until the next header of the same kind or end of file. A new `<global>` also clears the current `<master>` and `<group>`, and a new `<master>` clears the current `<group>` **(ours)** | /headers/ |
| `#define $NAME value` | supported. Substituted wherever `$NAME` appears in later text | /opcodes/define/ (SFZ v2) |
| `#include "file.sfz"` | supported, including nested includes. The path is relative to the **main** SFZ file's folder. Extensions `.sfz` and `.sfzh`. An include cycle is a load error | /opcodes/include/ (ARIA); cycle rule **(ours)** |
| `sample` values containing spaces | the value runs until the next `name=` token, a comment start, or end of line. Any character except `=` is allowed. Because of the comment rule, a path containing `//` or `/*` is cut short; this is reported as `missing_file` | "special characters allowed except =" (/opcodes/sample/); token rule **(ours)** |
| Path separators | `\` and `/` are both accepted and normalised to `/` | the reference uses both styles in examples; normalisation **(ours)** |
| Absolute sample paths | rejected and reported, so bundles stay portable (ADR 001: paths are relative) | **(ours)**. Cakewalk allows relative paths only, while ARIA and sfizz allow absolute (/opcodes/default_path/) |
| Note names (`c4`, `D#4`, `c#2`, `eb3`, `c-1`) for `key`, `lokey`, `hikey`, `pitch_keycenter` | supported, with **C4 = 60** (International Pitch Notation, so `c-1` = 0). Case-insensitive. One accidental, `#` or `b`. `e#`, `b#`, `fb` and `cb` are rejected and reported as `invalid_value`. Results outside 0–127 are invalid. Numbers are tried first; a value is read as a note name only if it is not an integer | C4 = 60 is stated on /tutorials/basics/ ("International Pitch Notation, which states C4=MIDI note number 60"). That page warns that many samplers use C3 = 60; /opcodes/octave_offset/ is the SFZ way to shift this and is deferred (§6). Parsing details follow sfizz's `readNoteValue` in `src/sfizz/Opcode.cpp`: the octave is added as `(octave + 1) * 12`; sharps are allowed on c d f g a; flats on d e g a b |

## 2. Supported headers

`<control>`, `<global>`, `<master>`, `<group>`, `<region>`.

* `<control>` takes only `default_path` in this subset. Its other opcodes (`note_offset`,
  `octave_offset`, `set_ccN`, `label_ccN`) are reported as unsupported.
* `<master>` is an ARIA header. ADR 002's first list left it out. It is added here because it
  is only an inheritance level and costs nothing to support.
* All other headers (`<curve>`, `<effect>`, `<midi>`, `<sample>`) are reported, and their
  contents are skipped.

## 3. Supported opcodes

Defaults and ranges come from each opcode's reference page. The "engine" column says what
the bridge produces.

### Mapping

| opcode | type · default · range | engine behaviour |
|---|---|---|
| `default_path` | string · — | prefix added to every `sample` path. Valid in `<control>` only |
| `sample` | string · — | the sample file for the region, relative to the SFZ file (or to `default_path`). Built-in generators: see §5 |
| `key` | int · — · 0–127, or −1 = never triggers | sets `lokey`, `hikey` and `pitch_keycenter`. Applied in file order, so a later `lokey`/`hikey` overrides it |
| `lokey` / `hikey` | int · 0 / 127 · 0–127 (−1 = no key trigger, SFZ v2) | key range of the region |
| `lovel` / `hivel` | int · 1 / 127 · 1–127 | velocity range, matched against `NoteEvent` strike scaled to 1–127 |
| `pitch_keycenter` | int · 60 · 0–127, or `sample` (SFZ v2) | root note. `sample` reads the root from the file's metadata (§4); if none is found, 60 is used and the region is reported |
| `pitch_keytrack` | int · 100 · −1200–1200 cents per key | added beyond ADR 002's list because drum kits rely on `0` |
| `tune` | int · 0 · −100–100 cents | fine tune. ARIA accepts about ±2400 and floats; we accept those values too and report them as an extension |
| `transpose` | int · 0 · −127–127 semitones | transpose |
| `seq_length` / `seq_position` | int · 1 / 1 · 1–100 | round robin. A value outside 1–100 (including `seq_position=0`, which the reference says most players don't play) becomes 1 and is reported as `divergent_value`. This matches sfizz, whose `Default::sequence` falls back to 1 for any out-of-range value, including values above 100 (`src/sfizz/Defaults.cpp`, `Opcode.cpp`) |
| `trigger` | enum · `attack` | `attack` and `release` are supported. Regions with `first`, `legato` or `release_key` are reported (deferred, §6) and not played, rather than triggered on the wrong event **(ours)** |

### Playback

| opcode | type · default · range | engine behaviour |
|---|---|---|
| `offset` | int · 0 · frames | playback start frame |
| `end` | int · whole sample · frames, inclusive | last frame played. `end=-1` means the region never plays. `end=0` is undefined in the reference and is **reported** (we treat it as "whole sample") |
| `loop_mode` (alias `loopmode`) | enum · `loop_continuous` if the file has loop points, else `no_loop` | values `no_loop`, `one_shot`, `loop_continuous`, `loop_sustain`. If unset, the file's first loop is used |
| `loop_start` / `loop_end` (aliases `loopstart` / `loopend`) | int · from the file's first loop, else 0 · frames, end inclusive | loop points |
| `volume` | float · 0 · −144–6 dB | region gain. Values above +6 are accepted and reported |
| `pan` | float · 0 · −100–100 % | stereo position |
| `amp_veltrack` | float · 100 · −100–100 % | how much amplitude follows velocity. Formula in §3.1 |

### Envelope and filter

| opcode | type · default · range | engine behaviour |
|---|---|---|
| `ampeg_attack` | float · 0 · 0–100 s | amp envelope attack |
| `ampeg_decay` | float · 0 · 0–100 s | decay |
| `ampeg_sustain` | float · 100 · 0–100 % | sustain level |
| `ampeg_release` | float · 0.001 · 0–100 s | release. We use the reference default of 0.001, not ARIA's 0.03 |
| `fil_type` (alias `filtype`) | enum · `lpf_2p` | SFZ v1 types: `lpf_1p`, `hpf_1p`, `lpf_2p`, `hpf_2p`, `bpf_2p`, `brf_2p`. SFZ v2 and ARIA types are reported, and the region falls back to `lpf_2p` |
| `cutoff` | float · unset = no filter · 0 to sample rate ÷ 2, in Hz | filter cutoff. `cutoff=0` differs between players, so it is reported and treated as "no filter" **(ours)** |
| `resonance` | float · 0 · 0–40 dB | filter resonance |

### 3.1 Velocity to amplitude

Let `v` be strike velocity in 1–127, `c = (v/127)²` (the default velocity curve), and
`t = amp_veltrack / 100`. The region's amplitude factor (linear, not dB) is:

| case | amplitude | basis |
|---|---|---|
| `t = 1` (default) | `c`, i.e. `20·log10((v/127)²)` dB | stated on /opcodes/amp_veltrack/ |
| `0 ≤ t ≤ 1` | `1 − t·(1 − c)` | the reference gives no formula for other values; taken from sfizz `velocityCurve` in `src/sfizz/RegionStateful.cpp`. At `t = 1` it reduces to the reference formula |
| `−1 ≤ t < 0` | `|t|·(1 − c)` | same sfizz source. At `t = −1`, `v = 127` is silent, as the reference says |

The negative case is not a mirror of the positive one: at `t = −0.5` the gain is at most
0.5. Values outside ±100 are clamped and reported as `out_of_range`. sfizz keeps them, so
this is a divergence **(ours)**. Custom curves (`amp_velcurve_N`) are deferred (§6).

Preset `expression` mappings (ADR 001) target the engine's envelope, filter and pitch
parameters. They are not SFZ opcodes. SFZ files carry no per-note expression of their own,
because every CC-driven opcode is deferred (§6), so the two never compete for one parameter.

### 3.2 Playback choices the reference leaves open (engine.hpp)

All **(ours)**:

* **Pan:** balance law. Centre leaves both channels at full level; `pan=-100` silences the
  right channel, and `pan=50` halves the left.
* **Envelope segments:** linear attack, decay and release.
* **Resampling:** linear interpolation. Its quality is good enough for tests, not for release; better
  interpolation is a later milestone.
* **Filters:** a zero-delay-feedback state-variable filter for the 2-pole types and a one-pole for `lpf_1p`
  / `hpf_1p`. `resonance` sets Q = max(0.707, 0.707 · 10^(dB/20)), so 0 dB is
  Butterworth.
* **Round robin:** each region keeps its own counter, as sfizz does.

## 4. Sample file formats

| format | status | decoder (licence checked at source before adding: ADR 002 rule 7) |
|---|---|---|
| WAV | **implemented** | dr_wav (dr_libs), vendored at `engine/third_party/dr_wav/` (pinned commit and SHA-256 in `SOURCE.md`). Licence: public domain (Unlicense) or MIT No Attribution; we use MIT-0 (`THIRD_PARTY_NOTICES`). Decoded to 32-bit float, interleaved |
| FLAC | planned | dr_flac (dr_libs). Same dual licence as dr_wav |
| Ogg Vorbis | planned | stb_vorbis (v1.25). Licence read at the end of `stb_vorbis.c`: MIT or public domain (Unlicense), the user's choice |
| AIFF | deferred | — |

The reference lists WAV and Ogg Vorbis for SFZ v1, and adds AIFF and FLAC for SFZ v2 and
ARIA (/opcodes/sample/).

### File metadata: loop points and root key

`loop_mode`'s default, `loop_start` / `loop_end` when unset, and `pitch_keycenter=sample`
all depend on metadata in the sample file.

| format | what we read | basis |
|---|---|---|
| WAV | **loops:** the `smpl` chunk's first loop (`drwav_smpl.pLoops[0]`: `firstSampleOffset`, `lastSampleOffset`, `type`). Only forward loops (`type` 0) are used; ping-pong and backward loops are reported and ignored. **Root key:** `smpl.midiUnityNote`, or `inst.midiUnityNote` if there is no `smpl` chunk **(ours: precedence)** | dr_wav parses `smpl`, `inst` and `acid` chunks when the file is opened with `drwav_init_file_with_metadata` / `drwav_init_memory_with_metadata` (not in sequential mode). Results are in `pWav->pMetadata[]` |
| FLAC | **none yet.** Loop and root metadata in the file are ignored, and a report entry says so | dr_flac passes APPLICATION and VORBIS_COMMENT blocks to a `drflac_meta_proc` callback raw and does not interpret loops; we would have to parse a `riff` APPLICATION block or loop tags ourselves |
| Ogg Vorbis | **none yet**, as for FLAC | `stb_vorbis_get_comment` returns raw `KEY=value` strings; nothing interprets loop tags |

Reading `smpl` from FLAC APPLICATION blocks and loop tags from Vorbis comments is deferred
(§6), because the tag conventions are not covered by any source read here.
The `smpl` loop end is **inclusive** (the end sample is played), the same as SFZ's
`loop_end`, so it is used unchanged. Evidence (2026-11-27): the RIFF spec wording as quoted by
the BASS docs (`TAG_SMPL_LOOP`) and the recordingblogs wiki ("the end sample is also
played"); dr_wav's comment on `lastSampleOffset` ("last sample to be played in the loop");
libsndfile (`src/wav.c`) and sfizz (`FileMetadata.cpp`) both add 1 on read to get an exclusive
end. The original RIFF PDF was not read directly.

Applying the metadata (`resolveSamples`):

* `loop_mode` unset → `loop_continuous` if the file has a usable forward loop, else
  `no_loop` (/opcodes/loop_mode/).
* `loop_start` / `loop_end` unset → taken from that loop. Opcodes always win over the file.
* `pitch_keycenter=sample` with no root key in the file → 60, reported as
  `divergent_value`.
* `offset`, `end`, `loop_start` and `loop_end` beyond the last frame are clamped to it and
  reported as `out_of_range` **(ours)**.
* A sample that cannot be decoded is reported as `invalid_value` on `sample`, and its regions
  do not play. Each file is decoded once and shared by every region using it.

## 5. Built-in generators

The reference lists `*sine`, `*saw`, `*square`, `*triangle`, `*tri` ("an alias for
triangle"), `*noise` and `*silence` as values of `sample`, and notes that engines may add
others (/opcodes/sample/). It says nothing about their pitch, level, length or noise colour,
so everything below except the names is **ours**.

| value | plays |
|---|---|
| `*silence` | nothing; the region exists (for example to be triggered) but makes no sound |
| `*sine` | sine |
| `*saw` | rising sawtooth, band-limited with PolyBLEP |
| `*square` | square, 50 % duty, band-limited with PolyBLEP |
| `*triangle`, `*tri` | triangle, band-limited with PolyBLAMP |
| `*noise` | white noise, uniform on [−1, 1), unpitched |
| any other `*name` | nothing; reported as `unsupported_opcode` on `sample` |

Generators are the engine's oscillator source (ADR 002 build step 4). They use the same
voice core as samples: envelope, filter, velocity, pan, `expression` mappings.

* **Pitch.** With no shift, a generator sounds at the equal-tempered frequency of its
  `pitch_keycenter` (default 60, so key 69 plays 440 Hz), as a sample sounds at its root.
  `pitch_keytrack`, `transpose`, `tune` and glide act as they do for samples.
* **Level.** Peak 1 before velocity and `volume`: sine RMS 0.707, saw and triangle 0.577,
  square 1.0.
* **Phase.** Each voice starts at phase 0. Each noise voice has its own seed, so a chord of
  noise is not one signal twice.
* **Length.** A generator has no frames. It sounds until its release ends. `offset`, `end`,
  `loop_mode`, `loop_start` and `loop_end` do not apply: they are reported as
  `unsupported_opcode` and reset. `end=-1` still means the region never plays.

Aliasing, measured at 2929.7 Hz and 48 kHz (`test_osc`): saw −27.8 dB and square −28.4 dB
of non-harmonic power, against −11.1 and −12.8 dB for the naive waveforms; triangle
−47.3 dB against −35.1 dB.

## 6. Deferred (reported on load)

* Keyswitches (`sw_*`).
* All CC-driven opcodes (`*_ccN`, `locc` / `hicc`, `set_ccN`).
* Modulation curves and `<curve>`.
* LFOs and the v2 flex envelopes.
* Effects and `<effect>`.
* The second filter (`fil2_type`, `cutoff2`, `resonance2`).
* SFZ v2 and ARIA filter types.
* `trigger=first|legato|release_key`.
* Polyphony groups (`group`, `off_by`). Hi-hat choke depends on these, so they are the first candidate.
* `lorand` / `hirand`.
* `note_offset` / `octave_offset`.
* Custom velocity curves (`amp_velcurve_N`).
* Loop and root metadata in FLAC and Ogg Vorbis files.
* AIFF.
* All other ARIA extensions.

## 7. Load report

Loading never drops anything silently (ADR 002 rule 4). Every load produces a report entry
for each:

| kind | example |
|---|---|
| `unsupported_opcode` | `sw_last=c1` at `piano.sfz:212`, 88 occurrences |
| `unsupported_header` | `<effect>` at `kit.sfz:3` |
| `out_of_range` | `volume=12` clamped to 6 |
| `divergent_value` | `end=0`, `seq_position=0`, `cutoff=0` |
| `invalid_value` | `key=e#4`, `lokey=c10` (132, above 127) |
| `ignored_metadata` | ping-pong loop in `a4.wav`; loop tags in a FLAC file |
| `extension_value` | `tune=-1200`, accepted beyond the SFZ v1 range |
| `missing_file` | `sample=Samples\a4.wav` not found |
| `rejected_path` | an absolute `sample` path |

Each entry carries the opcode, the header level, `file:line`, a count of repeats, and the
value used instead. The report is plain data. The UI shows it through the message bridge
(ADR 004), and tests assert on it.

## Tests (WP-11 done-criterion 1)

* Small hand-written `.sfz` fixtures in `engine/tests/`, at least one per row of §1 and §3,
  with expected values taken from the reference pages cited here.
* The CC0 / public-domain libraries named in ADR 001's verification log, kept as external
  test inputs and not committed. Before any of them is added to the repo, its own licence
  file is checked.
* Every fixture asserts the full load report as well as the translated model.
* Generators (§5): `engine/tests/test_osc.cpp` checks pitch against equal temperament,
  level and shape against the ideal waveforms, aliasing against a naive oscillator, and
  replays 005 (glide) and 002 (pressure) through an oscillator voice.

## Resolved questions (2026-11-27)

The answers are now in the sections above. Sources are cited there.

| # | question | answer |
|---|---|---|
| 1 | Accept `/* … */` comments? | yes, as sfizz does (§1). The reference shows only `//` |
| 2 | `amp_veltrack` formula | the reference covers `t = 1`; other values follow sfizz (§3.1) |
| 3 | Can the decoders read loop points and the root key? | dr_wav can (`smpl`, `inst`). dr_flac and stb_vorbis only pass raw metadata through, so FLAC and Ogg loop metadata are deferred (§4) |
| 4 | Is C4 = 60 stated in the reference? | yes, on /tutorials/basics/ (§1) |
| 5 | Is `#define` SFZ v2 and `#include` ARIA? | the pages say so. No behaviour impact; both are supported |

No open questions remain for the current subset. WAV loop-end inclusivity is settled in §4.
