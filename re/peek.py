#!/usr/bin/env python3
"""peek.py <vaddr-hex> [len]  -- read bytes from the arm64 slice by virtual address."""
import sys, struct, os

HERE = os.path.dirname(os.path.abspath(__file__))   # re/, wherever the repo lives

PATH = os.path.join(HERE, "rhd.arm64")

def load_segments(path):
    data = open(path, 'rb').read()
    magic, cputype, cpusub, ftype, ncmds, sizeofcmds, flags, _ = struct.unpack_from('<IiiIIIII', data, 0)
    assert magic == 0xfeedfacf, hex(magic)
    off = 32
    segs = []
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from('<II', data, off)
        if cmd == 0x19:  # LC_SEGMENT_64
            name = data[off+8:off+24].rstrip(b'\0').decode()
            vmaddr, vmsize, fileoff, filesize = struct.unpack_from('<QQQQ', data, off+24)
            segs.append((name, vmaddr, vmsize, fileoff, filesize))
        off += cmdsize
    return data, segs

def read(vaddr, n):
    data, segs = load_segments(PATH)
    for name, vmaddr, vmsize, fileoff, filesize in segs:
        if vmaddr <= vaddr < vmaddr + vmsize:
            rel = vaddr - vmaddr
            assert rel < filesize, f"{vaddr:#x} in {name} but past filesize (zero-fill/bss)"
            return data[fileoff+rel:fileoff+rel+n], name
    raise SystemExit("address not mapped")

if __name__ == '__main__':
    a = int(sys.argv[1], 16)
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 16
    b, seg = read(a, n)
    print(f"{a:#x} [{seg}]: {b.hex(' ')}")
    for i in range(0, len(b), 8):
        chunk = b[i:i+8]
        if len(chunk) == 8:
            print(f"  +{i:02x}: u64={struct.unpack('<Q', chunk)[0]:#018x} u32=({struct.unpack('<I',chunk)[0]},{struct.unpack('<I',chunk[4:])[0]})")
