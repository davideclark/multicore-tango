"""The WHDLoad launch floppy: Launcher/whdlaunch.adf on the card, put in DF0 by Play (WHDLoad).

An 880K OFS disk named WHDLAUNCH with one file, "launch", an AmigaDOS script of exactly 488 bytes (one data block).
It has no boot code, so the Amiga skips it and boots from DH0; S:User-Startup on system.hdf / system-net.hdf then
finds the volume and runs the script (USER_STARTUP below), which starts the game with WHDLoad from DH1.

The blocks are fixed: root 880, bitmap 881, file header 882, the script's data block 883. A launch changes only
block 883 (DATA_OFFSET, 512 bytes): the web launcher sends it with FTP REST + STOR, and a Pico command can write the
same block for the screens.

  python tools/whdlaunch.py out.adf "DH1:M/Menace" Menace.Slave PRELOAD     (a launch disk, for testing)
"""
import re
import struct
import sys
import time

BLOCKS = 1760
ROOT, BITMAP, HEADER, DATA = 880, 881, 882, 883
DATA_OFFSET = DATA * 512
SCRIPT_SIZE = 488                 # one OFS data block
VOLUME = "WHDLAUNCH"
FILE = "launch"
CARD_PATH = "Launcher/whdlaunch.adf"      # on the Tang's card
WORKBENCH = "Workbench 3.1 HD"            # the machine and hard disks Play WHDLoad uses (web/workbench.json)

# Added to S:User-Startup on system.hdf and system-net.hdf (tools/build_hdd.py). "Assign ... EXISTS" looks the
# volume up without a "please insert" requester when no launch disk is in.
USER_STARTUP = [";BEGIN NanoMig WHDLoad launch", "Assign >NIL: WHDLAUNCH: EXISTS", "If NOT WARN",
                "  Execute WHDLAUNCH:launch", "EndIf", ";END NanoMig WHDLoad launch"]


def reduced(s):
    """A title reduced for matching a game to its WHDLoad package: "R-Type" and "RType", "Chaos Engine, The" and
    "TheChaosEngine", "Populous & Data Disks" and "Populous&DataDisks" come out the same."""
    s = s.lower().replace("&", "and")
    s = re.sub(r",\s*the$", "", s)
    s = re.sub(r"[^a-z0-9]", "", s)
    return s[3:] if s.startswith("the") and len(s) > 6 else s


def matcher(index, manual):
    """index: web/whdload-index.json (tools/build_whdload_index.py, the games on games.hdf); manual:
    web/whdload-match.json, {"<games key>": "<package title>"} for titles whose names differ ("" = none).
    Returns find(key, title) -> the package or None."""
    by_name = {}
    for p in index:
        by_name.setdefault(reduced(p["title"]), p)
    by_title = {p["title"]: p for p in index}
    pinned = {k: by_title.get(v) for k, v in manual.items()}
    return lambda key, title: pinned[key] if key in pinned else by_name.get(reduced(title))


def pico_command(directory, slave, args=()):
    """The Pico's shell command that writes the same launch block (whdlaunch.c in the Pico firmware)."""
    q = lambda s: '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'
    return " ".join(["whd", q(directory), q(slave)] + [a if re.fullmatch(r'[^\s"\\]+', a) else q(a) for a in args])


def _checksum(block, at):
    """The OFS block checksum at byte `at`: all longs of the block sum to 0."""
    struct.pack_into(">I", block, at, 0)
    s = sum(struct.unpack(">128I", block)) & 0xFFFFFFFF
    struct.pack_into(">I", block, at, (-s) & 0xFFFFFFFF)


def _hash(name):
    h = len(name)
    for c in name.upper():
        h = (h * 13 + ord(c)) & 0x7FF
    return h % 72


def _bstr(block, at, s, size):
    b = s.encode("latin-1")[:size]
    block[at] = len(b)
    block[at + 1:at + 1 + len(b)] = b


def _date(block, at, t):
    days, rest = divmod(int(t) - 252460800, 86400)      # from 1 Jan 1978
    struct.pack_into(">III", block, at, max(days, 0), rest // 60, (rest % 60) * 50)


def script(directory, slave, args=()):
    """The launch script for one game: cd to its drawer on DH1, start WHDLoad. Padded to SCRIPT_SIZE with comment
    lines (an Execute script line is limited; one long run of spaces would not do)."""
    q = lambda s: '"' + s + '"'
    text = f"cd {q(directory)}\nWHDLoad SLAVE={q(slave)}" + "".join(" " + a for a in args) + "\n"
    raw = text.encode("latin-1")
    if len(raw) > SCRIPT_SIZE - 2:
        raise ValueError("launch line too long")
    pad = SCRIPT_SIZE - len(raw)
    raw += b";\n" * (pad // 2) + b"\n" * (pad % 2)
    return raw


def data_block(script_bytes):
    """Block 883: the OFS data block holding the script."""
    if len(script_bytes) != SCRIPT_SIZE:
        raise ValueError("script must be exactly %d bytes" % SCRIPT_SIZE)
    b = bytearray(512)
    struct.pack_into(">IIIII", b, 0, 8, HEADER, 1, SCRIPT_SIZE, 0)   # T_DATA, header, seq 1, size, no next
    b[24:] = script_bytes
    _checksum(b, 20)
    return bytes(b)


def disk(script_bytes, now=None):
    """The whole 880K launch disk."""
    now = time.time() if now is None else now
    img = bytearray(BLOCKS * 512)
    img[0:4] = b"DOS\0"                       # no boot code: not bootable, the Amiga goes on to DH0
    struct.pack_into(">I", img, 8, ROOT)

    root = bytearray(512)
    struct.pack_into(">IIIII", root, 0, 2, 0, 0, 72, 0)               # T_HEADER, ht_size 72
    struct.pack_into(">I", root, 24 + 4 * _hash(FILE), HEADER)
    struct.pack_into(">i", root, 0x138, -1)                            # bitmap valid
    struct.pack_into(">I", root, 0x13C, BITMAP)
    _date(root, 0x1A4, now)
    _bstr(root, 0x1B0, VOLUME, 30)
    _date(root, 0x1D8, now)
    _date(root, 0x1E4, now)
    struct.pack_into(">I", root, 0x1FC, 1)                             # ST_ROOT
    _checksum(root, 20)

    bm = bytearray(512)
    bits = [1] * (BLOCKS - 2)                                          # 1 = free, from block 2
    for used in (ROOT, BITMAP, HEADER, DATA):
        bits[used - 2] = 0
    for i, free in enumerate(bits):
        if free:
            w = 4 + (i // 32) * 4
            struct.pack_into(">I", bm, w, struct.unpack_from(">I", bm, w)[0] | (1 << (i % 32)))
    s = sum(struct.unpack(">127I", bm[4:])) & 0xFFFFFFFF
    struct.pack_into(">I", bm, 0, (-s) & 0xFFFFFFFF)

    hdr = bytearray(512)
    struct.pack_into(">IIIII", hdr, 0, 2, HEADER, 1, 0, DATA)          # T_HEADER, self, 1 data block, first
    struct.pack_into(">I", hdr, 24 + 71 * 4, DATA)                     # block table, filled from the end
    struct.pack_into(">I", hdr, 0x144, SCRIPT_SIZE)
    _date(hdr, 0x1A4, now)
    _bstr(hdr, 0x1B0, FILE, 30)
    struct.pack_into(">I", hdr, 0x1F4, ROOT)
    struct.pack_into(">i", hdr, 0x1FC, -3)                             # ST_FILE
    _checksum(hdr, 20)

    for n, b in ((ROOT, root), (BITMAP, bm), (HEADER, hdr), (DATA, data_block(script_bytes))):
        img[n * 512:(n + 1) * 512] = b
    return bytes(img)


def empty():
    """The disk as first copied to the card: a script that does nothing."""
    return disk(b";\n" * (SCRIPT_SIZE // 2))


if __name__ == "__main__":
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    with open(sys.argv[1], "wb") as f:
        f.write(disk(script(sys.argv[2], sys.argv[3], sys.argv[4:])))
