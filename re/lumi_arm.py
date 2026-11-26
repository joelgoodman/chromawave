#!/usr/bin/env python3
"""
lumi_arm.py  --  DRAFT reproducer sketch (NOT EXECUTED, NOT TESTED AGAINST HARDWARE)

Reverse-engineered from ROLI Hardware Driver 0.7.1 (build 20251014124911-8de40468),
arm64 slice, by static analysis only.

WHAT THIS DOES (by default: dry run, prints bytes, touches no hardware)
  Reproduces the Blocks-protocol "session" that roli::BlockImplementation /
  roli::ConnectedDeviceGroup maintain while the driver runs:

    1. deviceControl(1)  = "request topology"   (on open, then retried 1 s apart x3,
                                                 then every 30 s)
    2. deviceControl(2) + deviceControl(0)      every 200 ms per device
                                                (ConnectedDeviceGroup timer)
    3. deviceControl(3)  = heartbeat            every 400 ms per block
                                                (1666 ms when the flag at
                                                 BlockImplementation+0x5720 is 0)

  All four are 11-byte SysEx messages, fully determined (see REPORT.md).

USAGE
  python3 lumi_arm.py                 # dry run: print the exact byte sequences
  python3 lumi_arm.py --send "LUMI Keys BLOCK"   # actually send (NOT DONE HERE)

RISK / STATUS
  * Never run against the device during this analysis (read-only brief).
  * Priority order if you do test: heartbeat only (option B), because it is the
    only *periodic* host->device traffic in the driver; then add topology
    request; then the 200 ms poll pair.
"""

import argparse
import sys
import time

SYSEX_START = 0xF0
SYSEX_END = 0xF7

# ---------------------------------------------------------------------------
# Encoder -- mirrors roli::BlocksProtocol::HostPacketBuilder<N>
#   header: F0 00 21 10 77 <deviceIndex & 0x7F>            (6 bytes)
#   payload: 7-bit-per-byte packed bit stream, LSB first    (from byte 6)
#   checksum: c = len(payload); for b in payload: c = (3c + b) & 0xFF; chk = c & 0x7F
#   trailer: chk, F7
# Verified against 4,257 captured device->host messages with the same algorithm.
# ---------------------------------------------------------------------------
def build(device_index, fields):
    buf = bytearray([SYSEX_START, 0x00, 0x21, 0x10, 0x77, device_index & 0x7F])
    bitoff = 0
    for nbits, value in fields:
        done = 0
        while done < nbits:
            if bitoff == 0 and (nbits - done) <= 6:
                buf.append((value >> done) & 0x7F)
                bitoff = nbits - done
                break
            take = min(nbits - done, 7 - bitoff)
            if bitoff == 0:
                buf.append(0)
            buf[-1] |= ((value >> done) & ((1 << take) - 1)) << bitoff
            done += take
            bitoff += take
            if bitoff == 7:
                bitoff = 0
    payload = bytes(buf[6:])
    c = len(payload)
    for b in payload:
        c = (3 * c + b) & 0xFF
    buf.append(c & 0x7F)
    buf.append(SYSEX_END)
    return bytes(buf)


# 0x100135794  HostPacketBuilder<64>::deviceControlMessage(IntegerWithBitSize<9>)
# writes: writeBits(7, 1)   (host message type 1 = device control)
#         writeBits(9, cmd)
def device_control(idx, cmd):
    return build(idx, [(7, 0x01), (9, cmd)])


def topology_request(idx):   # 0x10013b938 uses idx 0x00
    return device_control(idx, 0x01)


def detach(idx):             # sent on PhysicalTopologySource::setActive(false)
    return device_control(idx, 0x02)


def heartbeat(idx):          # 0x100134724 (DetectorHolder::handleTimerTick)
    return device_control(idx, 0x03)


def poll(idx):               # 0x10013f064 (ConnectedDeviceGroup::timerCallback)
    return device_control(idx, 0x00)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--send", metavar="PORT_SUBSTRING", default=None,
                    help="e.g. 'LUMI Keys BLOCK' -- actually transmit (default: dry run)")
    ap.add_argument("--index", type=lambda s: int(s, 0), default=0x7D,
                    help="device index (0x7D = index the LUMI reports in its own "
                         "packets; driver uses 0x00 for the topology request)")
    ap.add_argument("--seconds", type=float, default=10.0)
    args = ap.parse_args()

    idx = args.index
    seq = {
        "topology(1)": topology_request(0x00),
        "detach(2)": detach(idx),
        "heartbeat(3)": heartbeat(idx),
        "poll(0)": poll(idx),
    }
    for name, msg in seq.items():
        print(f"{name:14s} {len(msg):2d}  {' '.join(f'{b:02X}' for b in msg)}")

    if args.send is None:
        print("\ndry run only -- pass --send '<port name substring>' to transmit")
        return

    # ---- real transport (never exercised here) ----------------------------
    # CoreMIDI via python-rtmidi / mido. The driver writes with
    #   MIDIDeviceConnection::sendMessageToDevice (0x100173c10)
    #   -> juce::MidiOutput-like object (connection+0x38) vtable+0x10
    #   -> MidiOutput::sendMessageNow  (bytes go out unmodified)
    import rtmidi  # noqa: F401  (only needed for --send)

    out = rtmidi.MidiOutput()
    ports = [out.get_port_name(i) for i in range(out.get_port_count())]
    matches = [i for i, p in enumerate(ports) if args.send in p]
    if not matches:
        sys.exit(f"no output port matching {args.send!r}; ports={ports}")
    out.open_port(matches[0])
    print(f"opened {ports[matches[0]]}")

    t0 = time.monotonic()
    last_hb = last_poll = last_topo = 0.0
    step_a_sent = False
    try:
        while time.monotonic() - t0 < args.seconds:
            now = time.monotonic() - t0
            if not step_a_sent:                     # step A: once at t=0
                out.send_message(topology_request(0x00))
                last_topo = now
                step_a_sent = True
            if now - last_topo >= 1.0 and now < 3.5:  # 3 retries, 1 s apart
                out.send_message(topology_request(0x00))
                last_topo = now
            if now - last_poll >= 0.200:            # step B: 200 ms group tick
                out.send_message(detach(idx))       # control 2
                out.send_message(poll(idx))         # control 0
                last_poll = now
            if now - last_hb >= 0.400:              # step C: 400 ms heartbeat
                out.send_message(heartbeat(idx))
                last_hb = now
            time.sleep(0.02)
    finally:
        out.close_port()


if __name__ == "__main__":
    main()
