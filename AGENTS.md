# Chromawave — project notes for agents

Chromawave is an open-source instrument (standalone app + DAW plugin) for any MIDI or
MPE controller: its own sound engine with SFZ import, chords, arpeggios, scales and user
presets, using per-note expression from controllers that have it. Device support is
data (profiles in `core/profiles/`); the LUMI Keys and the Orchid are the devices
measured so far. Start with `README.md` for status. This repo is the **clean** side: no
proprietary content, no patched binaries.

## Read first

- **`docs/SPEC.md` — the build spec. If you are an agent picking this up cold, start
  there.** It contains the rules, the architecture, the acceptance criteria and the
  work packages with file ownership.
- `docs/EXPRESSION-MODEL.md` — the canonical capability model. Design against this,
  not against one device.
- `docs/PROTOCOL.md` — measured LUMI SysEx protocol: framing, checksum, arming, MPE behaviour.
- `docs/DEVICE-MODEL.md` — what the LUMI physically is (4D, not 5D).
- `docs/PHASE0-preserve.md` — what was archived and why.
- `docs/BLOCKS-SERVER.md` — ROLI's local TCP interface (read-only reference).
- `re/REPORT.md` — static analysis of ROLI's driver (how arming works).

## Ground rules

- **No invented claims.** Capabilities and protocol facts must cite a capture in
  `captures/` or a document. Mark hypotheses as hypotheses.
- **Nothing from `tech-stuff` enters this repo**: no decryption tooling, no patched
  binaries, no ROLI/FXpansion content.
- Do not redistribute ROLI binaries, firmware images, or LittleFoot sources. Facts
  measured from them are fine to reimplement.
- Never flash firmware or write device config without explicit user consent.
- **No identifying information** (public repo): no serial numbers (also packed inside
  SysEx), usernames, absolute or home paths, emails, real names, hostnames, IPs or MACs.
  Redact captures before committing. Details in `CLAUDE.md`.
- When testing the keyboard, prompt the user in the conversation and prefer "hold a
  key, reply 'down'" over timed windows — timed prompts have repeatedly failed.

## Layout

```
archive/    imaged apps + SHA256SUMS (reference only, never shipped)
captures/   timestamped JSONL captures; the regression corpus
docs/       protocol, device model, expression model, preservation record
re/         static analysis of ROLI's driver
tools/      capture, analyse, encode/send, arming, blocks-server client
core/       header-only C++20 expression core (sysex, arming, input, router, harmony,
            profiles) + tests
engine/     sound engine: voices, oscillators, SFZ import, presets + tests
app/        app / plugin shell (WP-4 spike)
```

## Tools

```
tools/check.sh                      # build + every test + baselines (what CI runs)
.venv/bin/python tools/lumi_capture.py --list
.venv/bin/python tools/lumi_capture.py --out captures/x.jsonl --seconds 15
.venv/bin/python tools/lumi_analyze.py captures/x.jsonl
.venv/bin/python tools/lumi_arm.py --mode end-only --seconds 15
.venv/bin/python tools/lumi_send.py --command endAPIMode
```
