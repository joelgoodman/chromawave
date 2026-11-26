#!/usr/bin/env python3
"""Encode Blocks-protocol host->device messages exactly as ROLI Hardware Driver 0.7.1 does.

Derived from (all addresses arm64):
  roli::BlocksProtocol::HostPacketBuilder<64>::deviceControlMessage  @ 0x100135794
  roli::BlockImplementation<Detector>::buildAndSendPacket<64,...>    @ 0x1001355f8
  roli::ConnectedDeviceGroup<Detector>::sendTopologyRequest          @ 0x10013b938
  roli::BlockImplementation<Detector>::requestFactoryConfigSync      @ 0x10015634c
  roli::BlockImplementation<Detector>::setLocalConfigValue           @ 0x100154bf4
"""

def build(device_index, fields):
    """fields = list of (nbits, value). Returns full SysEx bytes.
    Byte 0..5 = F0 00 21 10 77 idx ; 7-bit-per-byte packed payload from byte 6 ;
    checksum = (3*c+b) over the payload, starting c = payload length ; then F7."""
    buf = bytearray([0xF0, 0x00, 0x21, 0x10, 0x77, device_index & 0x7F])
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
    payload = buf[6:]
    c = len(payload)
    for b in payload:
        c = (3 * c + b) & 0xFF
    buf.append(c & 0x7F)
    buf.append(0xF7)
    return bytes(buf)


def device_control(device_index, control):
    """HostMessageType 1: 7-bit type=1, then a 9-bit control value."""
    return build(device_index, [(7, 1), (9, control)])


def topology_request(device_index=0x00):
    return device_control(device_index, 1)


def heartbeat(device_index):
    return device_control(device_index, 3)


def detach(device_index):
    return device_control(device_index, 2)


def poll(device_index):
    return device_control(device_index, 0)


def factory_config_sync(device_index):
    return build(device_index, [(7, 0x10), (4, 2)])


if __name__ == "__main__":
    for idx in (0x00, 0x7D):
        print(f"idx {idx:#04x}")
        for name, f in (("topology(1)", topology_request),
                        ("detach(2)", detach),
                        ("heartbeat(3)", heartbeat),
                        ("poll(0)", poll),
                        ("factoryConfigSync", factory_config_sync)):
            m = f(idx)
            print(f"  {name:20s} {len(m):3d}  {' '.join(f'{b:02X}' for b in m)}")
