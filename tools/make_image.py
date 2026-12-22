"""Join the cores, Kickstarts and ROMs into one 8 MB flash image for the layout in docs/flash-layout.md, and check it.

  python tools/make_image.py <the Amiga core's name, e.g. u9-uc> [output]     default output: fpga/out/new-layout/flash.bin

The image contains copyrighted ROMs: git-ignored, never to be published. Nothing is written to a board."""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "fpga", "out")
FIVE = os.path.join(OUT, "five-machines", "got.bin")     # read back from Multicore-1: where the Kickstarts come from
CORE = 0xE0000
# address, room, what, the address its bitstream must hand over to
CORES = [(0x000000, 0x90000, "rescue", 0x090000), (0x090000, CORE, "amiga", 0x170000), (0x170000, CORE, "beeb", 0x250000),
         (0x250000, CORE, "master", 0x330000), (0x330000, CORE, "electron", 0x410000), (0x410000, CORE, "atom", 0x090000)]
DATA = [(0x680000, 0x80000, "Kickstart 3.1", FIVE, 0x480000), (0x5D0000, 0x88000, "Acorn ROMs", os.path.join(OUT, "acornroms-packed.bin"), 0),
        (0x700000, 0x40000, "Kickstart 1.3", FIVE, 0x700000), (0x780000, 0x80000, "Kickstart 2.04", FIVE, 0x780000)]


def read(path):
    with open(path, "rb") as f:
        return f.read()


def main():
    amiga = sys.argv[1]
    to = sys.argv[2] if len(sys.argv) > 2 else os.path.join(OUT, "new-layout", "flash.bin")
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

    for at, room, name, after in CORES:
        path = {"rescue": os.path.join(ROOT, "fpga", "build-rescue", "pass-plain", "impl", "pnr", "probe.bin"),
                "amiga": os.path.join(OUT, f"amiga-{amiga}.bin")}.get(name, os.path.join(OUT, f"acorn-{name}.bin"))
        with open(re.sub(r"\.bin$", ".fs", path), errors="replace") as f:
            m = re.search(r"MultiBootSPIAddr: 0x([0-9A-Fa-f]+)", f.read(4000))
        if not m or int(m.group(1), 16) != after:
            sys.exit(f"{name}: hands over to {m and m.group(1)}, not to {after:08X}")
        data = read(path)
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
