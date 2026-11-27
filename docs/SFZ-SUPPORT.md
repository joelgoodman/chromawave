# SFZ support

Owner: WP-11 (sound engine) · Decision: [ADR 002](adr/002-sound-engine.md) · Status:
**specification, nothing implemented yet**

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
| Comments: `//` to end of line | supported | used in reference examples; no dedicated spec page found |
| Comments: `/* … */` | **open question 1** | not shown on any page read |
| Header hierarchy: `<control>` → `<global>` → `<master>` → `<group>` → `<region>` | supported. A setting at a lower level overrides the one above it. Each header stays active until the next header of the same kind or end of file | /headers/ |
| `#define $NAME value` | supported. Substituted wherever `$NAME` appears in later text | /opcodes/define/ (SFZ v2) |
| `#include "file.sfz"` | supported, including nested includes. The path is relative to the **main** SFZ file's folder. Extensions `.sfz` and `.sfzh`. An include cycle is a load error | /opcodes/include/ (ARIA); cycle rule **(ours)** |
| `sample` values containing spaces | the value runs until the next `name=` token or end of line. Any character except `=` is allowed | "special characters allowed except =" (/opcodes/sample/); token rule **(ours)** |
| Path separators | `\` and `/` are both accepted and normalised to `/` | the reference uses both styles in examples; normalisation **(ours)** |
| Absolute sample paths | rejected and reported, so bundles stay portable (ADR 001: paths are relative) | **(ours)**. Cakewalk allows relative paths only, while ARIA and sfizz allow absolute (/opcodes/default_path/) |
| Note names (`c4`, `D#4`, `c#2`) for `key`, `lokey`, `hikey`, `pitch_keycenter` | supported, with **C4 = 60** | middle C = 60 is stated; the C4 octave convention is inferred from reference examples (`lokey=72` ≡ `c5`) |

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
| `pitch_keycenter` | int · 60 · 0–127, or `sample` (SFZ v2) | root note. `sample` reads the root from the file's metadata; if none is found, 60 is used and the region is reported |
| `pitch_keytrack` | int · 100 · −1200–1200 cents per key | added beyond ADR 002's list because drum kits rely on `0` |
| `tune` | int · 0 · −100–100 cents | fine tune. ARIA accepts about ±2400 and floats; we accept those values too and report them as an extension |
| `transpose` | int · 0 · −127–127 semitones | transpose |
| `seq_length` / `seq_position` | int · 1 / 1 · 1–100 | round robin. `seq_position=0` is treated as 1 and reported, as sfizz does (the reference says most players don't play it) |
| `trigger` | enum · `attack` | `attack` and `release` are supported. `first`, `legato` and `release_key` are reported (deferred, §6) |

### Playback

| opcode | type · default · range | engine behaviour |
|---|---|---|
| `offset` | int · 0 · frames | playback start frame |
| `end` | int · whole sample · frames, inclusive | last frame played. `end=-1` means the region never plays. `end=0` is undefined in the reference and is **reported** (we treat it as "whole sample") |
| `loop_mode` (alias `loopmode`) | enum · `loop_continuous` if the file has loop points, else `no_loop` | values `no_loop`, `one_shot`, `loop_continuous`, `loop_sustain`. If unset, the file's first loop is used |
| `loop_start` / `loop_end` (aliases `loopstart` / `loopend`) | int · from the file's first loop, else 0 · frames, end inclusive | loop points |
| `volume` | float · 0 · −144–6 dB | region gain. Values above +6 are accepted and reported |
| `pan` | float · 0 · −100–100 % | stereo position |
| `amp_veltrack` | float · 100 · −100–100 % | how much amplitude follows velocity. Uses the reference's gain formula (open question 2) |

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

Preset `expression` mappings (ADR 001) target the engine's envelope, filter and pitch
parameters. They are not SFZ opcodes. SFZ files carry no per-note expression of their own,
because every CC-driven opcode is deferred (§6), so the two never compete for one parameter.

## 4. Sample file formats

| format | status | decoder (licence checked at source before adding: ADR 002 rule 7) |
|---|---|---|
| WAV | planned, first | dr_wav (dr_libs; MIT-0 per ADR 001's log, not yet checked at source) |
| FLAC | planned | dr_flac (as above) |
| Ogg Vorbis | planned | stb_vorbis (public domain per ADR 002, not yet checked at source) |
| AIFF | deferred | — |

The reference lists WAV and Ogg Vorbis for SFZ v1, and adds AIFF and FLAC for SFZ v2 and
ARIA (/opcodes/sample/). Reading loop points and root note from file metadata, which
`loop_mode` and `pitch_keycenter=sample` need, depends on what the decoder exposes. That
is not verified yet (open question 3).

## 5. Built-in generators

`sample=*silence` is supported (the region plays nothing). `*sine`, `*saw`, `*square`,
`*triangle` / `*tri` and `*noise` are reported until the oscillator voice source exists
(ADR 002 build step 4). After that they map onto it.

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

## Open questions

| # | question | how to resolve |
|---|---|---|
| 1 | Should `/* … */` block comments be accepted? Real-world files may use them, but no page read shows them | survey the CC0 test libraries, and read sfizz's parser as a reference |
| 2 | Exact `amp_veltrack` gain formula | copy it from /opcodes/amp_veltrack/ into this file with the page cited, then test against it |
| 3 | Do dr_wav and dr_flac expose loop points (`smpl` chunk) and the root key? | read the decoder source when it is added |
| 4 | Is the C4 = 60 note-name convention stated anywhere in the reference, or only implied by its examples? | find it in the reference, or confirm with the CC0 libraries' files |
| 5 | Version conflict: the #define page says SFZ v2, #include says ARIA | no behaviour impact; note only |
