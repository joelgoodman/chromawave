# Release readiness (WP-10)

A checklist of what ships, what must never ship, and the evidence for each item.
Owner: WP-10 (`docs/SPEC.md` §8). This file only records state; fixes to other files
are listed in §8 for their owners.

Checked 2026-11-27 against commit `d2fb65d` plus this file. Re-checked the same day on
top of `d15b2d8` for the rows resolved by the docs and repo-hygiene pass (`README.md`,
`AGENTS.md`, `core/README.md`, ADR 001, PROTOCOL.md §16, `.gitignore`; §3, §6 and §8);
other rows were not re-checked. Status values:

* **met**: evidence in the repo shows it holds today.
* **not met**: evidence shows it does not hold, or required work has not been done.
* **unknown**: no evidence either way; anything said about it is a hypothesis.
* **n/a yet**: depends on something that does not exist yet (mostly the app, WP-4).

Re-run the checks in this file with the commands in §9.

---

## 1. What ships

Nothing is packaged for release today. `app/` holds the WP-4 spike (CLAP / VST3 / AUv2 /
standalone, macOS 11.0+), but there is no installer and no signed or distributed binary. The planned
deliverables are in `docs/SPEC.md` §1.

| artefact | ships? | status | evidence | remains |
|---|---|---|---|---|
| `core/` (`chromawave_core`, header-only C++20) + `core/profiles/*.json` | yes, as source and compiled into the app | met (builds, tests pass) | `tools/check.sh`: `test_core` 45, `test_harmony` 143, `test_json` 49, `test_profile` 93, all 0 failures; replay 029/002/034 baselines match | nothing for source release |
| `engine/` (sound engine, WP-11) | yes, compiled into the app | met (builds, tests pass) | `tools/check.sh`: `test_engine` 231, `test_voices` 84, `test_preset` 88, `test_osc` 82, all 0 failures | nothing for source release |
| Standalone app + DAW plugin (WP-4) | yes | not met (spike only) | `app/` spike passes `clap-validator`, the VST3 `validator` and `auval`; ADR 003 accepted, ADR 004 `Status: proposed` (`docs/adr/003-plugin-framework.md`, `docs/adr/004-gui.md`) | WP-4; plugin validators per format (SPEC WP-4 "done when") |
| Device doctor (SPEC §1 deliverable 3) | yes | not met (does not exist as a product) | no work package owns it in SPEC §8; `tools/*.py` are development tools | assign it a work package; decide whether it reuses `tools/` |
| `tools/*.py` | hypothesis: no (developer tools) | unknown | SPEC §1 does not list them as a deliverable; no `requirements.txt` is tracked | decide; if shipped, record `python-rtmidi` and `mido` licences in `THIRD_PARTY_NOTICES` (their licences are not recorded anywhere in the repo yet) |
| `captures/` | source repo only, not in app bundles | met | they are the test corpus (CLAUDE.md "Captures"); none is loaded by core or engine at runtime (only tests and `chromawave_replay` read them) | keep out of app bundles |
| `docs/`, `re/REPORT.md`, `re/BRIEF.md` | source repo only | met | tracked text; see §3 for review points | see §3 |
| Bundled sound content (samples, `.sfz`, presets) | planned | not met (none chosen, none in repo) | `git ls-files` has no `.wav`/`.sfz`/`.flac`; bundling rules in `docs/adr/002-sound-engine.md` decision 6 (CC0, public domain, CC-BY, CC-BY-SA only; never `-NC` or custom); ADR 001 verification log row 3 says "per-library licence files still to check before bundling" | check each library's own licence file before bundling; add attribution for CC-BY/CC-BY-SA |
| `THIRD_PARTY_NOTICES` inside every binary distribution | required | n/a yet | file exists at repo root; no packaging step exists to copy it | the WP-4 packaging step must include `LICENSE` and `THIRD_PARTY_NOTICES` |

Product acceptance (SPEC §7.1), for the release decision:

| # | criterion | status | evidence |
|---|---|---|---|
| 1 | cold machine, no vendor software, plays LUMI through the plugin | not met | SPEC §7.1: "Proven at core level (`029`); not yet proven through the plugin" |
| 2 | second unit / other firmware behaves the same or is detected | not met | one unit, firmware 1.3.9 only (`docs/OPEN-QUESTIONS.md` #3) |
| 3 | poly-AT device to MPE keeps per-note pressure (S49 path) | not met | no S49 capture (`docs/SPEC.md` §4.1: "not yet captured") |
| 4 | every claimed capability backed by a capture | met | LUMI `lights` is now `PASSIVE` (device-emitted LED frames in 029, no write claimed); every profile cites evidence (§5) |
| 5 | corpus replays in CI with exact counts, no hardware | met | `.github/workflows/ci.yml` runs `tools/check.sh` on macos-latest and ubuntu-24.04; SPEC WP-9 records run 46097460964 green |
| 6 | no firmware change needed for any shipped feature | met for core | arming uses only `requestTopology` + `endAPIMode` (§4); no firmware operation exists in code |

---

## 2. Licences

The project licence is MIT (`LICENSE`, "Copyright (c) 2026 The Chromawave
contributors"). Rule: no GPL/AGPL code in anything shipped (CLAUDE.md; ADR 001 §
constraints; ADR 003 constraint 1; ADR 004 constraint 2 also excludes statically
linked LGPL).

### 2.1 Third-party code in the repo

`git ls-files` shows exactly two vendored components, both under `*/third_party/`.

| component | path | licence | MIT-compatible | status | evidence | remains |
|---|---|---|---|---|---|---|
| jsmn | `core/third_party/jsmn/` (`jsmn.h`, `LICENSE`, `SOURCE.md`) | MIT, (c) 2010 Serge A. Zaitsev | yes | met | `SOURCE.md` pins commit `25647e692c79` and SHA-256s; `shasum -a 256` of `jsmn.h` (`c04533e9…14fb`) and `LICENSE` (`4675b94a…ed55`) match `SOURCE.md`; MIT text is in `THIRD_PARTY_NOTICES` | binary distributions must carry the MIT notice (it requires inclusion "in all copies or substantial portions") |
| dr_wav | `engine/third_party/dr_wav/dr_wav.h` (+ `SOURCE.md`) | Unlicense or MIT-0 at the user's choice; used under MIT-0 | yes | met | `SOURCE.md` pins commit `dfbebc36e7a1`; `shasum -a 256 dr_wav.h` = `b5e762ad…5969`, matches `SOURCE.md`; both licence texts are at the end of the header; MIT-0 text is in `THIRD_PARTY_NOTICES` | none required (MIT-0 needs no attribution); there is no separate `LICENSE` file in that directory, the header carries it |
| `dr_wav_impl.c` | `engine/third_party/dr_wav/` | ours (MIT) | yes | met | 5-line file that defines `DR_WAV_IMPLEMENTATION` / `DR_WAV_NO_STDIO` and includes the header | it is our code inside `third_party/`; harmless, but a reader may mistake it for upstream code (§8) |

No other third-party source is tracked: every other tracked file is under `core/`,
`engine/`, `docs/`, `tools/`, `captures/`, `re/`, `.github/`, or is a root file
(`AGENTS.md`, `CLAUDE.md`, `LICENSE`, `THIRD_PARTY_NOTICES`, `.gitignore`,
`archive/SHA256SUMS.txt`). `git grep -i 'gpl'` outside `archive/` finds only policy
text in CLAUDE.md and the ADRs, no licence headers.

### 2.2 Licence items for release

| item | status | evidence | remains |
|---|---|---|---|
| no GPL/AGPL code in the repo | met | §2.1 | keep checking each new dependency at source (ADR 002 decision 7) |
| Surge XT not embedded | met | not in `git ls-files`; rejected in ADR 001 and ADR 002 (GPL-3.0) | WP-5 may drive Surge XT as an external test synth only, never link it |
| `THIRD_PARTY_NOTICES` lists every vendored component | met | entries for dr_wav and jsmn, matching §2.1 | add an entry before any new dependency lands |
| plugin framework keeps binaries MIT-compatible | unknown | ADR 003 proposes CLAP + clap-wrapper (MIT) with iPlug2 fallback; not accepted until its spike gate passes. ADR 003 records that clap-wrapper's AAX path is "GPL-3 or Avid licence" and Windows ASIO "GPL-3 or Steinberg licence" | accept ADR 003; build without AAX and without ASIO unless the vendor licence is obtained; resolve ADR 003 gate row 7 (VST trademark/logo condition, AudioUnitSDK NOTICE) |
| GUI stack keeps binaries MIT-compatible | unknown | ADR 004 proposes choc WebView, Visage fallback, Qt rejected (LGPL static linking) | accept ADR 004 after its spike gate |
| VST3 SDK licence | unknown | ADR 001 log row 4: "MIT since 3.8 (2025-10) per Steinberg's dev portal" (secondary source); ADR 003 gate row 7 still open | read the licence file in the pinned SDK when it is vendored |
| bundled sound content licences | not met (nothing chosen) | ADR 002 decision 6; ADR 001 log row 3 | per-library licence file check, attribution file for CC-BY/CC-BY-SA |
| Python tool dependencies (`rtmidi`, `mido`) | unknown | not recorded anywhere in the repo; no pinned requirements file | only matters if tools ship (§1) |

---

## 3. Must not ship

Sources of the rules: SPEC §2 rules 4-6, CLAUDE.md, `docs/PHASE0-preserve.md`
"Legal / IP flags", `.gitignore`.

| item | status | evidence | remains |
|---|---|---|---|
| imaged ROLI/FXpansion apps (`archive/apps/…`, `archive/ROLI Hardware Driver`) | met | `.gitignore` line 3 `/archive/*`, line 4 keeps only `SHA256SUMS.txt`; `git check-ignore -v --no-index "archive/ROLI Hardware Driver"` matches `.gitignore:3`; `git ls-files archive` = `archive/SHA256SUMS.txt` only | — |
| `archive/SHA256SUMS.txt` (487 lines of hashes and vendor file paths) | met (tracked by design) | `.gitignore` line 4; it holds hashes and path names, no vendor bytes | keep out of app bundles |
| ROLI driver binaries and dumps in `re/` (`rhd.bin`, `rhd.arm64`, `text.txt`, `symbols_arm64*.txt`) | met | `.gitignore` ignores `/re/*` and re-includes only the 8 tracked files (`git ls-files re`) by name; `git check-ignore -v --no-index` matches each dump name and a new dummy file in `re/` to `/re/*`; `git ls-files -ci --exclude-standard` is empty (no tracked file is ignored) | a new tracked file in `re/` needs its own `!` line in `.gitignore` |
| ROLI firmware images | met | none found on disk either (`docs/PHASE0-preserve.md`: "No `.bin`/`.hex`/`.dfu` device image has been found"); none tracked | — |
| `.littlefoot` sources | met | `git rev-list --objects --all` lists no `.littlefoot` path in any commit; `archive/SHA256SUMS.txt` names 70 `.littlefoot` paths but contains only their hashes; `.gitignore` has a global `*.littlefoot` rule (`git check-ignore -v --no-index` on a dummy `docs/x.littlefoot` matches it) | — |
| ROLI sound content (Studio Player / Equator2 / Studio Drums content, ROLI presets, the sampled `/Volumes/MakeBox/ROLI Capture` set) | met | no audio or preset files tracked; ADR 001: "ROLI presets and content are never loaded or copied"; the MakeBox set is on an external volume, referenced only by path in `docs/PHASE0-preserve.md` | never use those recordings as engine test fixtures or bundled content |
| anything from `../tech-stuff` | met as far as the repo shows | `git grep -i tech-stuff` hits only the rule text in AGENTS.md, CLAUDE.md, SPEC, CHARACTER.md and `docs/PHASE0-preserve.md`; that directory was not read for this checklist | — |
| vendor material in git history | met | `git log --all --diff-filter=D` lists no deleted files (nothing was committed then removed); the largest blobs in history are `dr_wav.h` (347,697 B) and `captures/005_studio_mode_bend_long.jsonl` (208,758 B) | — |

Tracked files that look like vendor material, reviewed one by one:

| path | what it is | verdict |
|---|---|---|
| `captures/hub_12910_raw.bin` (573 B), `captures/hub_arm_response.bin` (549 B) | bytes received from ROLI's local TCP server (`2C 9E B4 F2` framing, `docs/BLOCKS-SERVER.md`), written by `tools/blocks_server.py` | protocol captures, not vendor binaries; keep in the repo, keep out of app bundles |
| `captures/hub_12910_devices.txt`, `captures/hub_12911_hello.txt` | the same feed as text | as above |
| `re/dis.sh`, `re/fn.py`, `re/peek.py`, `re/sym.py` | our scripts that read the untracked driver binary | contain no vendor bytes. `re/fn.py`, `re/peek.py` and `re/sym.py` hard-code an absolute home-directory path (§8) |
| `re/REPORT.md` (34 KB), `re/BRIEF.md` | static-analysis findings about the ROLI driver | no disassembly listings (a search for address-prefixed arm64 instruction lines finds 0); it quotes single instructions, symbol names and string constants inline (e.g. line 153). Hypothesis: that is fact-level description allowed by SPEC rule 5; worth a human review before a public release |
| `re/blocks_encode.py`, `re/lumi_arm.py` | our encoders | no vendor bytes |
| `docs/PROTOCOL.md` §4 | the config ID table from `ConfigIds.littlefoot` and MPE defaults from `MPE.mode` | names and numbers, not source code. `docs/PHASE0-preserve.md` says config IDs are "fine to reimplement". Hypothesis: low risk; human review recommended |

Personal or unit-identifying data in tracked files (not vendor material, but it goes
public with the repo):

* Hardware serial numbers of the test LUMI and Orchid: `docs/SPEC.md` §4.1,
  `docs/BLOCKS-SERVER.md`, `docs/devices/orchid.md`, `captures/hub_12910_devices.txt`.
* An absolute home-directory path in `re/fn.py`, `re/peek.py`, `re/sym.py`.

Status: serial numbers **met**: at the owner's request they were replaced with
placeholders in every tracked file and throughout git history, including the LUMI serial
bit-packed in the topology SysEx of 14 captures (CLAUDE.md "Captures" records the
exception). The `re/` scripts now locate their files relative to themselves, and
`tools/check.sh` fails on home paths and email addresses in tracked files.

---

## 4. What the software writes to devices

Rule: no firmware or config writes, no LED writes, only documented query/keepalive
messages (CLAUDE.md; SPEC §2 rule 2).

| item | status | evidence | remains |
|---|---|---|---|
| core sends only `requestTopology` (once) and `endAPIMode` (every period) | met | `core/include/chromawave/arming.hpp` lines 45-52: `RequestTopology` to index `0x00` once, then `EndApiMode` to `0x7D`; activation only for `SEND_KEEPALIVE` profiles. Bytes and effect: `docs/PROTOCOL.md`, SPEC §4.2, `captures/029_cold_confirm.jsonl` | — |
| core can build no other device command | met | `sysex.hpp` `HostCommand` has only `BeginApiMode 0x00`, `RequestTopology 0x01`, `EndApiMode 0x02`, `Ping 0x03`; no config (`0x76`), LED, firmware or factory-reset builder exists (`git grep -i '0x76\|factory\|flash'` over `core`/`engine`/`tools` finds only README and profile text) | `BeginApiMode` is buildable but `Arming` never sends it; keep it that way (PROTOCOL.md: raw-touch mode, 0 notes, capture `026`) |
| no LED writes | met | no LED encoder in code; LUMI profile notes "do not write"; WP-2 not started (`docs/LED-PROTOCOL.md` does not exist) | WP-2 [HW] |
| no config writes | met | no encoder; `docs/CONFIG-PROTOCOL.md` does not exist; addressing open (`docs/OPEN-QUESTIONS.md` #1). The only config write in the corpus is `captures/006_config_write.jsonl`, made by ROLI Dashboard, not by us (`docs/PROTOCOL.md` §8) | WP-3 [HW] |
| no firmware operation | met | none in code. `docs/PHASE0-preserve.md`: "Nothing has been flashed"; firmware transport unknown (`docs/PROTOCOL.md` §16 item 5) | — |
| Orchid receives only performance MIDI | unknown | `034_orchid_bidir.jsonl` shows host-to-device traffic is possible; the app does not exist, so what it will echo to the device port is not defined | WP-4 must define what goes to device output ports |
| development tools stay within the rule | met with a caveat | `tools/lumi_send.py` `COMMANDS` = `requestTopology`, `endAPIMode`, `ping`, `beginAPIMode`; `tools/lumi_arm.py --mode driver` sends `beginAPIMode` (raw-touch state, `026`); `tools/blocks_server.py request-block` sends one `RequestBlock` frame to the local ROLI server on 127.0.0.1, not to the device | `beginAPIMode` is a documented device command but CLAUDE.md says don't use it; tools are not shipped (§1) |

---

## 5. Device support

| device | profile | status | measured (evidence) | unverified |
|---|---|---|---|---|
| ROLI LUMI Keys (`2AF4:0E00`, fw 1.3.9) | `core/profiles/roli-lumi-keys.json` | supported at core level; not through an app | arming from cold (029: 112 messages to 112 events); press = channel pressure (002: 562 `press=`); per-note bend through 48 st, no RPN (005, PROTOCOL.md); lift = note-off velocity (029: all 55 note-offs are `8n` with velocity > 0, counted for this checklist); 4D, no CC74 (DEVICE-MODEL.md, SPEC §4.1) | other units and firmware (OPEN-QUESTIONS #3); BLE MIDI (#4); whether RPN 0 appears at cold-plug (PROTOCOL.md §3a, "To be confirmed at cold-plug"); `lights: PASSIVE`: device-emitted LED frames only (029); writing waits on OPEN-QUESTIONS #2 |
| Telepathic Instruments Orchid (`37BE:0001`, fw 4.0.1) | `core/profiles/telepathic-orchid.json` | supported for ch1 performance and ch3 chord | enumerates only after user picks USB mode (`usbwatch_orchid.txt`); ch1 and ch3 duplicate chords; no expression (034, `docs/devices/orchid.md`) | ch2 bass and ch4 drums content (OPEN-QUESTIONS #7); clock stall (#6, "probable, not proven"); `lift` is declared `NONE` while EXPRESSION-MODEL's matrix says "unverified"; `config: DEVICE_ONLY` declared, and `profile.hpp` now requires `config` on every profile |
| Native Instruments Kontrol S49 Mk3 | none | not supported | nothing: SPEC §4.1 "not yet captured"; WP-1 "the S49 profile waits on WP-6 captures" | everything in SPEC §4.1 for the S49 (poly-AT, MIDI mode, NI agent, release velocity, Light Guide) is from documentation, not capture (OPEN-QUESTIONS #5) |
| any other class-compliant MIDI controller | `core/profiles/generic-midi.json` (fallback) | plays notes and velocity | `Registry::match` returns it only when no VID/PID or name matches; 034/035 replay correctly as plain MIDI 1.0; pitch bend and channel pressure stay global controls for the app layer, never per-note (`test_profile`) | no capture of a non-listed device; multi-part devices still need their own profile (no channel roles); capability auto-discovery is OPEN-QUESTIONS #8 |

---

## 6. Naming and trademarks

Intent (CLAUDE.md; ADR 001 context): an alternative to ROLI Studio Player, not a clone,
not ROLI's product. Product name: Chromawave (`LICENSE`, `core/CMakeLists.txt`
`project(chromawave_core)`, git remote `github.com/joelgoodman/chromawave`).

| item | status | evidence | remains |
|---|---|---|---|
| product and library names contain no vendor mark | met | `chromawave_core`, `chromawave_engine`, preset `"format": "chromawave-preset"` (`docs/PRESET-FORMAT.md` §9 records the rename from `roli-preset`) | — |
| vendor names used only to name the hardware (nominative use) | met in code | profile id `roli-lumi-keys`, `sysex.hpp` "ROLI packet builder", `tools/lumi_capture.py` docstring all identify hardware or protocol | — |
| top-level `README.md` | met | `README.md`: name, what it is (an instrument for any MIDI / MPE controller), pre-release status with each capability pointing at its test or doc, devices as a status table, build and test commands, layout, licence pointer (`LICENSE`, `THIRD_PARTY_NOTICES`), contribution rules | keep its status section in step with SPEC §8 |
| `AGENTS.md` presents the project as Chromawave | met | line 1 `# Chromawave — project notes for agents`; the intro describes an instrument for any MIDI or MPE controller, with LUMI and Orchid as the measured devices; the layout block lists `engine/` and `app/` | — |
| ADR 001 example uses the old `"format": "roli-preset"` | met (annotated) | `docs/adr/001-preset-format.md` keeps the original example under a dated note (2026-11-27) pointing to `"chromawave-preset"` and PRESET-FORMAT.md §9; `engine/tests/test_preset.cpp` checks that `"roli-preset"` is rejected | — |
| `core/README.md` is current | met (not naming) | the header table lists `harmony.hpp`, `profile.hpp`, `json.hpp`; all four core test binaries with their counts; "Not here yet" no longer lists the profile registry and points to `app/` for the shell | — |
| VST / AU logo and trademark conditions | unknown | ADR 003 gate row 7 open | resolve with WP-4 |

---

## 7. Open questions that block a release

From `docs/OPEN-QUESTIONS.md` (OQ) and SPEC §9 (SQ). "Blocks" means it blocks a public
release as defined by SPEC §7.1, not a feature.

| question | blocks release? | why |
|---|---|---|
| OQ 3 / SQ 3: unit and firmware variance (one LUMI, fw 1.3.9) | yes | SPEC §7.1 criterion 2; SQ 3 lists it as blocking "release" |
| S49 capture (OQ 5 / SQ 5) | yes, if the S49 is a launch device | SPEC §7.1 criterion 3 is the S49 path |
| WP-4 app + ADR 003 / ADR 004 spike gates | yes | no shippable artefact without them (§1) |
| OQ 6, OQ 7 / SQ 6: Orchid clock stall, ch2/ch4 | no, if release notes list Orchid as ch1/ch3 only | ch1/ch3 are measured (034) |
| OQ 4 / SQ 4: BLE MIDI on LUMI | no, if release is USB-only | transport choice |
| OQ 1 / SQ 1: config write addressing | no | config stays `DEVICE_ONLY`; no write is shipped |
| OQ 2 / SQ 2: LED frames | no, if no light feature ships | the LUMI profile now says `PASSIVE` (§5) |
| OQ 8 / SQ 7: auto-discovery | no, unless "any MIDI controller" is a launch claim | see §5 last row |
| ADR 001 "Unverified" list and per-library content licences | yes, if content is bundled | §2.2 |

Note: SPEC §9 has 7 rows and OPEN-QUESTIONS.md has 8, because SPEC row 6 merges the
Orchid clock stall and the ch2/ch4 question. The numbering differs; the content does
not.

---

## 8. Changes needed in files WP-10 does not own

Recorded here for their owners; WP-10 did not edit them.

1. ~~**`.gitignore`**: add global `*.littlefoot`, and ignore `re/*` except the tracked
   findings and scripts.~~ Done 2026-11-27 (§3).
2. ~~**Top-level `README.md`**: name, one-line description, licence pointer.~~ Done
   2026-11-27 (§6).
3. ~~**`AGENTS.md`**: retitle from "roli" to Chromawave; layout block lacks `engine/`.~~
   Done 2026-11-27 (§6).
4. ~~**`core/profiles/roli-lumi-keys.json`** (WP-1): `lights: PER_KEY_WRITABLE` has no
   write evidence.~~ Done 2026-11-27: `PASSIVE` in the profile, EXPRESSION-MODEL §3/§7/§8
   and SPEC §6's example.
5. ~~**`core/profiles/telepathic-orchid.json`** (WP-1): declare `config`, as CLAUDE.md
   requires every capability to be declared.~~ Done 2026-11-27: `config: DEVICE_ONLY`.
6. ~~**`re/fn.py`, `re/peek.py`, `re/sym.py`**: replace the absolute home-directory paths
   with paths relative to the script (as `re/dis.sh` already does).~~ Done 2026-11-27: paths are relative to the scripts.
7. ~~**`docs/SPEC.md`**: WP-9 says "all seven test binaries" while `tools/check.sh` runs
   eight (`test_osc` added); §3 repository map lacks `engine/` and `.github/`; §7.3
   baselines list only `test_core`. WP-10 row status: see the report below.~~ Done 2026-11-27: SPEC says "every test binary".
8. ~~**`CLAUDE.md`**: the baseline table lacks `test_engine` 231, `test_voices` 84,
   `test_osc` 82, which `tools/check.sh` enforces; `tools/check.sh`'s header says the
   two tables must be updated together.~~ Done 2026-11-27: the table lists every binary.
9. ~~**`core/README.md`**: remove "Device profile registry" from "Not here yet".~~ Done
   2026-11-27 (§6).
10. ~~**`docs/adr/001-preset-format.md`**: example `"format": "roli-preset"`.~~ Annotated
    2026-11-27 (§6).
11. **`engine/third_party/dr_wav/dr_wav_impl.c`**: our code inside `third_party/`;
    either move it next to `sample.hpp` or note it in `SOURCE.md`.
12. ~~**`docs/PROTOCOL.md` §16**: item 1 ("Checksum algorithm") is stale; §7 records it
    as solved on 1388/1388 messages.~~ Done 2026-11-27: item 1 marked resolved, citing
    §7 and a re-check over the current corpus (2793 messages, 0 failures).
13. ~~**Personal paths** (§3): the home-directory paths in `re/` are an owner decision (serial numbers are done).~~ Done 2026-11-27: serials redacted everywhere, `re/` paths removed, guard in `tools/check.sh`.

---

## 9. How to re-verify

```bash
tools/check.sh                                     # all baselines
git ls-files | wc -l                               # 124 at d2fb65d
git ls-files | grep -vE '^(captures|core|engine|docs|tools)/'
git rev-list --objects --all | awk '{print $2}' | sort -u \
  | grep -iE 'archive/|\.littlefoot|re/rhd|symbols|\.app/|firmware|\.sfz|\.wav'
git check-ignore -v --no-index "archive/ROLI Hardware Driver" re/rhd.bin re/rhd.arm64
git log --all --diff-filter=D --name-only          # empty: nothing committed then removed
shasum -a 256 core/third_party/jsmn/jsmn.h core/third_party/jsmn/LICENSE \
  engine/third_party/dr_wav/dr_wav.h               # compare with each SOURCE.md
git grep -n -i 'gpl' -- ':!archive'
```

---

## Report

* **What changed:** new `docs/RELEASE-READINESS.md`.
* **Files:** `docs/RELEASE-READINESS.md` only.
* **Tests run and result:** `tools/check.sh`: all eight test binaries match their
  baselines, 029/002/034 replay baselines match, "check: all baselines match".
* **Captures added:** none.
* **Open questions:** §7; no new rows for OPEN-QUESTIONS.md. The LUMI
  lights label (§5) is now `PASSIVE`, matching the evidence.
* **Confidence:** high for the git and licence findings (command output above, hashes
  match `SOURCE.md`); medium for the vendor-material verdicts on `re/REPORT.md` and
  PROTOCOL.md §4, which are judgement calls flagged for human review.
