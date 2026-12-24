"""Read the disk list of an MMFS collection: from a BEEB.MMB file, or from a whole card image that has one in its
first (FAT16 or FAT32) partition, where it has to lie in one piece, as MMFS needs it too.

A collection is one or more parts of 511 disks: an 8 KB table (16 bytes a disk: the name in the first 12, its state in the
last), then the disks, 200 KB each. "*DIN <number>" counts through the parts.
"""
import struct

DISK = 200 * 1024
PART = 0x2000 + 511 * DISK
FORMATTED = (0x00, 0x0F)            # locked, unlocked; 0xF0 = not formatted, 0xFF = not there


def in_image(f):
    """(offset, size) of BEEB.MMB in a card image."""
    f.seek(0)
    start = struct.unpack_from("<I", f.read(512), 446 + 8)[0] * 512
    f.seek(start)
    b = f.read(512)
    sector, per, reserved, fats, root_entries = struct.unpack_from("<HBHBH", b, 11)
    fat = struct.unpack_from("<H", b, 22)[0] or struct.unpack_from("<I", b, 36)[0]
    root = start + (reserved + fats * fat) * sector
    data = root + root_entries * 32
    if not root_entries:
        root = data + (struct.unpack_from("<I", b, 44)[0] - 2) * per * sector
    f.seek(root)
    table = f.read(512 * 32)
    for i in range(0, len(table), 32):
        e = table[i:i + 32]
        if e[0] == 0:
            break
        if e[:11] == b"BEEB    MMB":
            cluster = struct.unpack_from("<H", e, 26)[0] | struct.unpack_from("<H", e, 20)[0] << 16
            return data + (cluster - 2) * per * sector, struct.unpack_from("<I", e, 28)[0]
    raise ValueError("no BEEB.MMB in the image's root folder")


def disks(path):
    """[(number, name)] of the formatted disks."""
    out = []
    with open(path, "rb") as f:
        if path.lower().endswith(".img"):
            offset, size = in_image(f)
        else:
            offset, size = 0, f.seek(0, 2)
        for part in range(min(16, -(-size // PART))):
            f.seek(offset + part * PART)
            table = f.read(0x2000)
            for i in range(511):
                e = table[16 + 16 * i:32 + 16 * i]
                if len(e) == 16 and e[15] in FORMATTED:
                    out.append((part * 511 + i, e[:12].split(b"\0")[0].decode("latin-1").strip()))
    return out


def catalogue(side):
    """A disk's own DFS catalogue from its first 512 bytes: title, boot option (0 none, 1 *LOAD, 2 *RUN, 3 *EXEC !BOOT) and files."""
    a, b = side[:256], side[256:512]
    files = []
    if len(b) < 256 or b[5] & 7 or b[5] > 31 * 8:
        return {"title": "", "opt": 0, "files": []}
    for i in range(b[5] // 8):
        n, d = a[8 + 8 * i:16 + 8 * i], b[8 + 8 * i:16 + 8 * i]
        hi = d[6]
        name = bytes(c & 0x7F for c in n[:7]).decode("ascii").rstrip()
        folder = chr(n[7] & 0x7F)
        files.append({"name": f"{folder}.{name}", "size": d[4] | d[5] << 8 | (hi >> 4 & 3) << 16,
                      "load": d[0] | d[1] << 8, "exec": d[2] | d[3] << 8, "at": (d[7] | (hi & 3) << 8) * 256})
    title = bytes(c & 0x7F for c in a[:8] + b[:4]).split(b"\0")[0].decode("ascii").strip()
    return {"title": title, "opt": b[6] >> 4 & 3, "files": files}


def collection(path):
    """Every formatted disk with its catalogue: [{"n", "name", "opt", "files"}]. A file is BASIC when it starts with a
    program line (0D, the line number's high byte below 80): the address in the catalogue doesn't tell reliably."""
    out = []
    with open(path, "rb") as f:
        offset = in_image(f)[0] if path.lower().endswith(".img") else 0
        for n, name in disks(path):
            f.seek(offset + n // 511 * PART + 0x2000 + n % 511 * DISK)
            out.append(contents(n, name, f.read(DISK)))
    return out


def contents(n, name, disk):
    """One disk of the collection, from its bytes."""
    c = catalogue(disk[:512])
    for x in c["files"]:
        start = disk[x["at"]:x["at"] + 4]
        x["basic"] = len(start) == 4 and start[0] == 0x0D and start[1] < 0x80 and start[3] >= 4
    return {"n": n, "name": name or c["title"], "opt": c["opt"], "files": c["files"]}


def read_file(path, n, name):
    """One file of disk n."""
    with open(path, "rb") as f:
        offset = in_image(f)[0] if path.lower().endswith(".img") else 0
        start = offset + n // 511 * PART + 0x2000 + n % 511 * DISK
        f.seek(start)
        head = f.read(512)
        for i in range(head[256 + 5] // 8):
            e, d = head[8 + 8 * i:16 + 8 * i], head[264 + 8 * i:272 + 8 * i]
            if f"{chr(e[7] & 0x7F)}.{bytes(c & 0x7F for c in e[:7]).decode('ascii').rstrip()}" == name:
                f.seek(start + (d[7] | (d[6] & 3) << 8) * 256)
                return f.read(d[4] | d[5] << 8 | (d[6] >> 4 & 3) << 16)
    raise KeyError(name)
