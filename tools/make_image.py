"""Join the cores, Kickstarts and ROMs into one 8 MB flash image for the layout in docs/flash-layout.md, and check it.

  python tools/make_image.py <the Amiga core's name, e.g. u9-one> <output> stand-in|trial|rescue

stand-in: the core at 0 only hands over (on Multicore-1 since 2026-12-22). trial: the same, and the rescue core in the C64's place, between the Atom
and the Amiga, so that a power-on doesn't depend on it. rescue: the rescue core at 0 (docs/rescue.md).
The next core's address is three bytes of a bitstream with no checksum over them (built with three addresses and compared,
2026-12-23), so the Atom core needn't be rebuilt for another one.

The image contains copyrighted ROMs: git-ignored, never to be published. Nothing is written to a board."""
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "fpga", "out")
FIVE = os.path.join(OUT, "five-machines", "got.bin")     # read back from Multicore-1: where the Kickstarts come from
CORE = 0xE0000
# address, room, what, the address its bitstream must hand over to
def cores(kind):
    first = "rescue" if kind == "rescue" else "stand-in"
    after_atom = {"stand-in": 0x090000, "trial": 0x4F0000, "rescue": 0}[kind]
    return [(0x000000, 0x90000, first, 0x090000), (0x090000, CORE, "amiga", 0x170000), (0x170000, CORE, "beeb", 0x250000), (0x250000, CORE, "master", 0x330000),
            (0x330000, CORE, "electron", 0x410000), (0x410000, CORE, "atom", after_atom)] + ([(0x4F0000, CORE, "rescue", 0x090000)] if kind == "trial" else [])


NEXT_AT = 0x38
def next_core(data):
    """where this bitstream hands over to"""
    if data[22:24] != b"\xa5\xc3" or data[0x34:0x38] != b"\xd2\x00\xff\xff" or data[NEXT_AT] or data[0x3C] != 0x12:
        sys.exit("not a bitstream as expected")
    return int.from_bytes(data[NEXT_AT:NEXT_AT + 4], "big")


DATA = [(0x680000, 0x80000, "Kickstart 3.1", FIVE, 0x480000), (0x5D0000, 0x88000, "Acorn ROMs", os.path.join(OUT, "acornroms-packed.bin"), 0),
        (0x700000, 0x40000, "Kickstart 1.3", FIVE, 0x700000), (0x780000, 0x80000, "Kickstart 2.04", FIVE, 0x780000)]


def read(path):
    with open(path, "rb") as f:
        return f.read()


def main():
    if len(sys.argv) != 4 or sys.argv[3] not in ("stand-in", "trial", "rescue"):
        sys.exit(__doc__)
    amiga, to, kind = sys.argv[1:]
    image, used = bytearray(b"\xff" * 0x800000), []

    def place(at, room, what, data):
        if len(data) > room:
            sys.exit(f"{what}: {len(data)} bytes don't fit in {room}")
        for a, b, other in used:
            if at < b and a < at + room:
                sys.exit(f"{what} overlaps {other}")
        used.append((at, at + room, what))
        image[at:at + len(data)] = data
        print(f"0x{at:06X}  {len(data):7} bytes  {hashlib.md5(data).hexdigest()}  {what}")

    for at, room, name, after in cores(kind):
        path = {"stand-in": os.path.join(ROOT, "fpga", "build-rescue", "pass-plain", "impl", "pnr", "probe.bin"), "rescue": os.path.join(OUT, "rescue.bin"),
                "amiga": os.path.join(OUT, f"amiga-{amiga}.bin")}.get(name, os.path.join(OUT, f"acorn-{name}.bin"))
        data = read(path)
        if next_core(data) != after:
            if name != "atom":
                sys.exit(f"{name}: hands over to {next_core(data):06X}, not to {after:06X}")
            data = data[:NEXT_AT] + after.to_bytes(4, "big") + data[NEXT_AT + 4:]
        if len(data) == 0x100000:               # the Acorn cores come padded to 1 MB
            if any(data[CORE:]):
                sys.exit(f"{name}: bigger than {CORE} bytes")
            data = data[:CORE]
        place(at, room, name, data)
    for at, room, what, path, offset in DATA:
        data = read(path)[offset:offset + room]
        if len(data) != room or data.count(data[0]) == room:
            sys.exit(f"{what}: not in {path}")
        place(at, room, what, data)
    os.makedirs(os.path.dirname(to), exist_ok=True)
    with open(to, "wb") as f:
        f.write(image)
    print(f"{to}: md5 {hashlib.md5(image).hexdigest()}")


if __name__ == "__main__":
    main()
