"""Join the C64's drive ROMs (git-ignored, copyrighted) into the 128 KB for the flash (docs/c64.md).

  python tools/make_c64_roms.py        roms/c64/*.bin -> fpga/out/c64roms.bin

Needed: CBM DOS 2.6, 1541-c000.325302-01.bin + 1541-e000.901229-05.bin. Optional: dolphin.bin (32 KB), speeddos.bin, jiffydos.bin (16 KB).
A place in the menu without its own ROM gets CBM DOS too, so that no choice leaves the C64 without a drive."""
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIR = os.path.join(ROOT, "roms", "c64")


def rom(name, size):
    path = os.path.join(DIR, name)
    if not os.path.exists(path):
        return None
    data = open(path, "rb").read()
    if len(data) != size:
        sys.exit(f"{name}: {len(data)} bytes, expected {size}")
    return data


def total(data):
    """the drive's own checksum: the bytes added up with the carry; it must be the page the ROM starts at"""
    s = 0
    for b in data:
        s += b
        s = (s & 255) + (s >> 8)
    return s


low, high = rom("1541-c000.325302-01.bin", 0x2000), rom("1541-e000.901229-05.bin", 0x2000)
if not low or not high:
    sys.exit(__doc__)
if (total(low), total(high)) != (0xC0, 0xE0):
    sys.exit(f"damaged CBM DOS: sums {total(low):02x} {total(high):02x}, expected c0 e0")
cbm, out = low + high, b""
for name, size in (("dolphin.bin", 0x8000), (None, 0), ("speeddos.bin", 0x4000), ("jiffydos.bin", 0x4000)):
    data = rom(name, size) if name else None
    # each place is the drive's 0x8000-0xFFFF; a 16 KB ROM belongs in the upper half
    out += (data or cbm).rjust(0x8000, b"\xff")
    print(f"{name or 'CBM DOS':14}", "in" if data or not name else "not there: CBM DOS instead")
to = os.path.join(ROOT, "fpga", "out", "c64roms.bin")
open(to, "wb").write(out)
print(to, len(out), "bytes, md5", hashlib.md5(out).hexdigest())
