# The ROLI blocks server (local TCP interface)

Discovered 2026-11-20. This is the interface ROLI's own apps use; it is the most
practical route to controlling the LUMI without the GUI.

## Process

`~/Library/LaunchAgents/com.roli.roliblocksserver.plist`, `KeepAlive = true`:

```
ProgramArguments = /bin/sh -c 'exec "$HOME/Applications/ROLI Hardware Driver"'
```

So the binary is a **server kept alive by launchd**. Killing it respawns it in about
a second — which is why a `kill` test cannot produce "no ROLI process" state, and
why the respawn accidentally re-armed the keyboard (`docs/PROTOCOL.md` §10).

Version reported: **0.7.1**, build `20251014124911-8de40468`.

## Ports

| port | behaviour |
|---|---|
| **12910** | **device-state feed.** On connect: the driver banner, then `Devices`, then `DevicesAdded` with one record per device. Pushes subsequent changes. |
| **12911** | hello/version endpoint, `poll_interval = 3000` in ROLI Connect's JS (`blocks_server_port: 12911`, name `roli-hub`). Returns a single 122-byte frame: `<RoliHardwareDriver driverVersion="0.7.1" buildID="…"/>`. |

## Framing

Observed on both ports:

```
2C 9E B4 F2           4-byte magic
<u32 LE>              payload length
<payload>             nested length-prefixed binary with ASCII keys
```

The payload is **not** XML and not JSON. Keys are ASCII (`driverVersion`,
`DevicesAdded`, `Block`, `serial`, …); a value is preceded by a small type byte and
a length. It behaves like a compact tnetstring-style encoding and needs a proper
decoder — `tools/blocks_server_read.py` currently treats payloads as text and
therefore mangles binary values. That is the next tool to write.

## Device record (as decoded from `captures/hub_12910_devices.txt`)

| key | value |
|---|---|
| `serial` | `LKBDXXXXXXXXXXXX` |
| `blockVersion` | **`1.3.9`** (firmware) |
| `name` | `LUMI Keys Studio Block` |
| `type` | `lightkey` |
| `description` | `ROLI Piano M (6x3)` |
| `area` | `0 0 6 3` |
| `width` / `height` | 6 / 3 |
| `masterBlock`, `masterUid`, `rotation` | present |
| `isCharging`, `connectedViaBluetooth`, `locked`, `battery` | present |
| `memorySize`, `modelVariant` | present |

Note `description = ROLI Piano M (6x3)`: the LUMI Keys is the same product as the
Piano M, which explains why this device speaks a newer protocol than the 2016
BLOCKS enum in `WeAreROLI/roli_blocks_basics`.

## Why this matters

* Full device state, including **firmware version and battery**, without opening USB
  or reverse-engineering descriptors.
* The serial is the same identifier the SysEx topology index refers to, so this feed
  and the MIDI stream can be correlated.
* It is the natural place to look for the **arm/disarm command** — Connect's JS calls
  `local-devices:connect` / `local-devices:disconnect`, and those almost certainly
  become requests to this server. Replaying that one command would give us
  Dashboard-free operation without reimplementing USB.
