# Phase 0 — preservation record

Date: 2026-11-20. All paths relative to repo root unless absolute.

## What was imaged

`archive/apps/` (726 MB total, copied with `ditto`, originals untouched in `/Applications`):

| app | size | why it matters |
|---|---|---|
| `ROLI Dashboard.app` | 8.6 MB | LittleFoot on-device program **source**, `.mode` XML configs, firmware updater UI |
| `ROLI Connect.app` | 312 MB | Electron front end; IPC names for the hardware driver; bundled LittleFoot payloads |
| `ROLI Connect arm64.app` | 322 MB | second copy (native arm64) |
| `Equator2.app` | 25 MB | MPE sound-side oracle |
| `ROLI Studio Player.app` | 29 MB | sound-side oracle |
| `ROLI Studio Drums.app` | 23 MB | sound-side oracle |

`archive/ROLI Hardware Driver` (6.6 MB, universal x86_64+arm64) — **the protocol engine**.
It is a daemon, already running on this machine (PID observed 2340). ROLI Connect does not
speak USB itself: it sends Electron IPC messages to this driver
(`local-devices:configure-block`, `local-devices:factory-reset-block`,
`local-devices:smart-factory-reset-block`, `local-devices:launch-rhd`). No CLI `--help`.

## Recovered primary sources (inside the imaged Dashboard)

* `Contents/Resources/LittleFoot/*.littlefoot` — 17 on-device programs, **plaintext source**
  (LittleFoot is ROLI's on-device scripting language). Targets: Lightpad (14), Seaboard (1),
  Loop (1), Loop/Live/Touch/Developer Control (1). **No LUMI-specific target.**
* `Contents/Resources/LittleFootLibrary/` — `NoteGridBase` (25 KB), `AppleControlSurface`
  (43 KB), `ClusterSync`, `ConfigIds`, `RPNHandler`, `Scale`.
* `*.littlefootModes/*.mode` — XML files, one `<variable name= value=>` per config item.
  These are the **authoritative config schema and defaults**, not a guess.
* ROLI Connect `Contents/Resources/app/resources/extra/firmware/{default,garageband}/` —
  `padblock` / `loopblock` / `seaboardblock` `.littlefoot` payloads used for factory setup.

## Firmware update path (evidence)

* Dashboard binary strings: `/firmware/`, `/firmware_versions/update_to/`,
  `firmwareUpdate.zip`, `FirmwareDownloadThread`, `FirmwareUpdateTransferFinalise`,
  `Timeout when uploading firmware`, **"Firmware updates require BT LE MIDI to function"**,
  **"Manually update firmware" / "Please choose a firmware file to upload"**.
* API hosts still reachable **today**: `https://api.roli.com/api/v1` → HTTP 404 (server up,
  wrong path), `https://roli.com` → 302. So the CDN is alive as of 2026-11-20; the exact
  firmware endpoints are not yet recovered.
* The local `firmware/` dir inside ROLI Connect contains **LittleFoot scripts, not binary
  firmware**. No `.bin`/`.hex`/`.dfu` device image has been found on disk yet.

### Offline restore verdict (provisional)

A manual, file-based firmware update path exists in Dashboard, so offline restore is
plausible **iff** a firmware image can be obtained. Obtaining one is the open item:
either recover the exact `api.roli.com` endpoint while it is up, or capture the driver's
own update traffic. Nothing has been flashed and nothing will be without explicit consent.

## Sound-side oracle (remounted 2026-11-20)

`/Volumes/MakeBox/ROLI Capture` (56 GB) — see its `README.md`. Relevant to the controller
contract: `Expression/` holds presets sampled across a **press × slide grid**, where
**press = channel pressure 0–127** and **slide = CC74 0–127**. That independently confirms
the MPE mapping the LUMI must emit. `Preset reference/`, `Instruments dry/`, `Wavetables/`
cover the rest of the sound side.

**Warning:** that README states cached Equator2 entitlements expired **2026-11-09**, eleven
days ago. Do not assume Equator2 still authorises; a third-party MPE synth (Surge XT) is the
safer independent oracle for the definition-of-done.

## Legal / IP flags

* The imaged apps are ROLI/FXpansion copyrighted binaries. Kept for personal archival and
  interoperability analysis. **Do not redistribute the apps, the firmware images, or the
  LittleFoot sources verbatim in a shipped product.** Facts learned from them (message
  formats, config IDs, scale bitmasks) are fine to reimplement.
* `tech-stuff` separately contains a patched Cypher2 binary and content-decryption tools.
  None of that may enter this repo or its hand-off artefacts. This repo is the clean side.
* No hardware has been opened; no SWD/JTAG work has been done or is currently needed.
