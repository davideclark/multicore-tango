"""Make, or check, an update file for a USB stick (docs/updates.md).

  python tools/make_update.py make <flash image> <release> "<text>" <part>[,<part>...]     -> fpga/out/updates/multicore-<release>.tup
  python tools/make_update.py check <file.tup> [flash image]                              with an image: are its parts the same?

A part pico=<firmware.uf2> is the Pico's own firmware (tools/build_pico.py), installed first (docs/pico-updates.md).
Parts: amiga beeb master electron atom c64; and, with copyrighted ROMs in them, so the file is then named ...-private.tup and must only go
to people who may have them: acorn-roms c64-roms kick31 kick13 kick204. The image is one of tools/make_image.py's."""
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from make_image import next_core

HEAD, LAYOUT, BOARD, CORE = 4096, 1, "tangnano20k-dualdb9", 907418
# the same table as in the Pico's update.c
AREAS = {"amiga": (0x090000, 0xE0000), "beeb": (0x170000, 0xE0000), "master": (0x250000, 0xE0000), "electron": (0x330000, 0xE0000), "atom": (0x410000, 0xE0000),
         "c64": (0x4F0000, 0xE0000), "acorn-roms": (0x5D0000, 0x88000), "c64-roms": (0x660000, 0x20000), "kick31": (0x680000, 0x80000),
         "kick13": (0x700000, 0x40000), "kick204": (0x780000, 0x80000), "pico": (0, 0x1F0000)}
CORES = {"amiga": 0x170000, "beeb": 0x250000, "master": 0x330000, "electron": 0x410000, "atom": 0x4F0000, "c64": 0}     # and where each hands over to


def make(release, text, parts):
    """parts: {name: bytes}"""
    if not 1 <= release <= 63 or not text or len(text) > 80 or not text.isascii() or not text.isprintable():
        sys.exit("the release must be a number from 1 to 63 (the Pico notes no higher one), the text 1 to 80 plain characters")
    lines, body, place = [], bytearray(), HEAD
    for name, data in parts.items():
        at, room = AREAS[name]
        assert 0 < len(data) <= room, name
        lines.append(f"part {name} {at:x} {len(data):x} {zlib.crc32(data):08x} {place:x}")
        padded = data + b"\xff" * (-len(data) % HEAD)
        body += padded
        place += len(padded)
    head = "\n".join(["MULTICORE-UPDATE 1", f"release {release}", f"text {text}", f"board {BOARD}", f"layout {LAYOUT}", "signature none", *lines, ""])
    head += f"end {zlib.crc32(head.encode()):08x}\n"
    assert len(head) <= HEAD
    return head.encode().ljust(HEAD) + bytes(body)


def cut(image, name):
    at, room = AREAS[name]
    data = image[at:at + room]
    if name in CORES:
        if next_core(data) != CORES[name]:
            sys.exit(f"{name}: hands over to {next_core(data):06x}, not to {CORES[name]:06x}")
        if len(set(data[CORE:])) > 1:
            sys.exit(f"{name}: longer than a core")
        return data[:CORE]
    if data.count(data[0]) == room:
        sys.exit(f"{name}: empty in this image")
    return data


def pico_firmware(uf2):
    with open(uf2, "rb") as f:
        u = f.read()
    d = bytearray()
    for i in range(0, len(u), 512):
        at, n = struct.unpack_from("<II", u, i + 12)
        if at != 0x10000000 + len(d):
            sys.exit(f"{uf2}: not a firmware in one piece")
        d += u[i + 32:i + 32 + n]
    if b"\x42\x01\x21\x10\x48\x02" not in d[:1024]:
        sys.exit(f"{uf2}: no version in it (needs multi14 or newer)")
    return bytes(d)


def check(blob):
    """returns (release, text, {name: data}) or exits"""
    head = blob[:HEAD].decode("ascii")
    top, _, end = head.partition("\nend ")
    if not head.startswith("MULTICORE-UPDATE 1\n") or not end or int(end.split()[0], 16) != zlib.crc32((top + "\n").encode()):
        sys.exit("damaged header")
    got = dict(x.split(" ", 1) for x in top.split("\n")[1:] if not x.startswith("part "))
    if (got["board"], got["layout"], got["signature"]) != (BOARD, str(LAYOUT), "none"):
        sys.exit("for another board, layout or firmware")
    parts = {}
    for x in top.split("\n"):
        if x.startswith("part "):
            name, at, size, crc, place = x.split()[1:]
            data = blob[int(place, 16):][:int(size, 16)]
            if AREAS[name][0] != int(at, 16) or len(data) != int(size, 16) or zlib.crc32(data) != int(crc, 16):
                sys.exit(f"{name}: damaged")
            parts[name] = data
    return int(got["release"]), got["text"], parts


def main():
    a = sys.argv[1:]
    if len(a) == 5 and a[0] == "make":
        with open(a[1], "rb") as f:
            image = f.read()
        names = a[4].split(",")
        uf2 = [n[5:] for n in names if n.startswith("pico=")]
        names = [n.split("=")[0] for n in names]
        if ("pico" in names) != (len(uf2) == 1):
            sys.exit("the Pico's part is pico=<firmware.uf2>")
        if len(image) != 0x800000 or not set(names) <= set(AREAS) or len(set(names)) != len(names):
            sys.exit(__doc__)
        if "atom" in names and "c64" not in names:
            print("note: this Atom hands over to the C64; a board without one gets stuck behind the Atom")
        blob = make(int(a[2]), a[3], {n: pico_firmware(uf2[0]) if n == "pico" else cut(image, n) for n in names})
        private = not set(names) <= {*CORES, "pico"}
        to = os.path.join(ROOT, "fpga", "out", "updates", f"multicore-{int(a[2])}{'-private' if private else ''}.tup")
        if os.path.exists(to):
            sys.exit(f"{to} exists: use the next release number")
        os.makedirs(os.path.dirname(to), exist_ok=True)
        with open(to, "wb") as f:
            f.write(blob)
        a = ["check", to, a[1]]
        if private:
            print("CONTAINS COPYRIGHTED ROMS: never publish it")
    if len(a) not in (2, 3) or a[0] != "check":
        sys.exit(__doc__)
    with open(a[1], "rb") as f:
        release, text, parts = check(f.read())
    print(f"{a[1]}\nrelease {release}: {text}")
    image = open(a[2], "rb").read() if len(a) == 3 else None
    for name, data in parts.items():
        at = AREAS[name][0]
        print(f"  {name:10} {len(data):7} bytes" + ("" if image is None or name == "pico" else ", same as the image" if image[at:at + len(data)] == data else ", DIFFERENT from the image"))


if __name__ == "__main__":
    main()
