"""Writing an 880K OFS floppy (ADF) with a few files and folders, in plain Python: the reference for the phones'
writers (Kotlin, Swift), which have no amitools (docs/whdload-update-check-design-2026-12-11.md). Used for the
slave update floppies (tools/whdupdate.py disk()).

Layout, as AmigaDOS's own format leaves it: boot block "DOS\\0" (not bootable), root block 880, the bitmap in 881,
then every header, extension and data block in turn from 882 on. A file's header keeps its first 72 data block
numbers (newest first, from the end of the table); more go in extension blocks. Names hash as AmigaDOS does without
international mode; a name already in a hash slot is chained behind it. All dates are the one `when` given, so the
same input makes the same bytes on every client.

  python tools/ofs.py out.adf VOLUME file1 [dir/file2 ...]    (each file from the current folder, same path on disk)
"""
import datetime
import struct
import sys

BLOCK = 512
BLOCKS = 1760
ROOT = 880
BITMAP = 881
HT = 72                     # hash table / data block table size
DATA = BLOCK - 24           # OFS data bytes per block
T_HEADER, T_DATA, T_LIST = 2, 8, 16
ST_ROOT, ST_USERDIR, ST_FILE = 1, 2, -3
EPOCH = datetime.datetime(1978, 1, 1)


def name_hash(name):
    h = len(name)
    for c in name:
        o = ord(c)
        h = (h * 13 + (o - 32 if 97 <= o <= 122 else o)) & 0x7FF      # a-z only: not international mode
    return h % HT


def _stamp(when):
    d = when - EPOCH
    mins = d.seconds // 60
    ticks = (d.seconds % 60) * 50
    return d.days, mins, ticks


class _Disk:
    def __init__(self):
        self.img = bytearray(BLOCKS * BLOCK)
        self.free = list(range(ROOT + 2, BLOCKS)) + list(range(2, ROOT))   # after the root first, as AmigaDOS
        self.used = []

    def alloc(self):
        if not self.free:
            raise ValueError("the floppy is full")
        b = self.free.pop(0)
        self.used.append(b)
        return b

    def long(self, block, at, v):
        struct.pack_into(">i" if v < 0 else ">I", self.img, block * BLOCK + at, v)

    def get(self, block, at):
        return struct.unpack_from(">I", self.img, block * BLOCK + at)[0]

    def name(self, block, name):
        raw = name.encode("latin-1")[:30]
        self.img[block * BLOCK + 432] = len(raw)
        self.img[block * BLOCK + 433:block * BLOCK + 433 + len(raw)] = raw

    def stamp(self, block, at, when):
        for i, v in enumerate(_stamp(when)):
            self.long(block, at + 4 * i, v)

    def checksum(self, block, at=20):
        self.long(block, at, 0)
        s = sum(struct.unpack_from(">128I", self.img, block * BLOCK)) & 0xFFFFFFFF
        self.long(block, at, (-s) & 0xFFFFFFFF)

    def link(self, parent, block, name):
        """Puts header `block` into its parent's hash table (behind any already in that slot)."""
        slot = 24 + 4 * name_hash(name)
        cur = self.get(parent, slot)
        if not cur:
            self.long(parent, slot, block)
            return
        while self.get(cur, 496):
            cur = self.get(cur, 496)
        self.long(cur, 496, block)


def make(volume, files, when=datetime.datetime(2026, 1, 1)):
    """files: [(path, bytes)], path "a/b/name" ('/' between folders; folders are made as needed, in that order).
    Returns the ADF's bytes."""
    d = _Disk()
    img = d.img
    img[0:4] = b"DOS\0"
    d.long(0, 8, ROOT)
    # root
    d.long(ROOT, 0, T_HEADER)
    d.long(ROOT, 12, HT)
    d.long(ROOT, 312, 0xFFFFFFFF)          # the bitmap is valid
    d.long(ROOT, 316, BITMAP)
    d.stamp(ROOT, 420, when)
    d.name(ROOT, volume)
    d.stamp(ROOT, 472, when)
    d.stamp(ROOT, 484, when)
    d.long(ROOT, 508, ST_ROOT)
    dirs = {"": ROOT}

    def folder(path):
        if path in dirs:
            return dirs[path]
        parent_path, _, name = path.rpartition("/")
        parent = folder(parent_path)
        b = d.alloc()
        d.long(b, 0, T_HEADER)
        d.long(b, 4, b)
        d.stamp(b, 420, when)
        d.name(b, name)
        d.long(b, 500, parent)
        d.long(b, 508, ST_USERDIR)
        d.link(parent, b, name)
        dirs[path] = b
        return b

    for path, data in files:
        parent_path, _, name = path.rpartition("/")
        parent = folder(parent_path)
        head = d.alloc()
        n = (len(data) + DATA - 1) // DATA
        # the blocks in the order they are taken: header, its data (up to 72), extension, its data, ...
        tables, blocks = [head], []
        for i in range(n):
            if i and i % HT == 0:
                tables.append(d.alloc())
            blocks.append(d.alloc())
        for i, b in enumerate(blocks):
            chunk = data[i * DATA:(i + 1) * DATA]
            d.long(b, 0, T_DATA)
            d.long(b, 4, head)
            d.long(b, 8, i + 1)
            d.long(b, 12, len(chunk))
            d.long(b, 16, blocks[i + 1] if i + 1 < n else 0)
            img[b * BLOCK + 24:b * BLOCK + 24 + len(chunk)] = chunk
            d.checksum(b)
        for t, tb in enumerate(tables):
            mine = blocks[t * HT:(t + 1) * HT]
            for k, b in enumerate(mine):
                d.long(tb, 308 - 4 * k, b)
            d.long(tb, 0, T_HEADER if t == 0 else T_LIST)
            d.long(tb, 4, tb)
            d.long(tb, 8, len(mine))
            d.long(tb, 16, mine[0] if mine and t == 0 else 0)
            d.long(tb, 504, tables[t + 1] if t + 1 < len(tables) else 0)
            d.long(tb, 508, ST_FILE)
            if t:
                d.long(tb, 500, head)
        d.long(head, 324, len(data))
        d.stamp(head, 420, when)
        d.name(head, name)
        d.long(head, 500, parent)
        d.link(parent, head, name)
    # checksums of the headers (after all links are in), then the bitmap
    for b in [ROOT] + d.used:
        if d.get(b, 0) in (T_HEADER, T_LIST):
            d.checksum(b)
    used = {0, 1, ROOT, BITMAP} | set(d.used)
    for blk in range(2, BLOCKS):
        if blk not in used:
            bit = blk - 2
            at = BITMAP * BLOCK + 4 + (bit // 32) * 4
            v = struct.unpack_from(">I", img, at)[0] | (1 << (bit % 32))
            struct.pack_into(">I", img, at, v)
    d.checksum(BITMAP, 0)
    return bytes(img)


def read_file(adf, name):
    """The bytes of a file in an OFS floppy's root folder (as the Amiga wrote it, e.g. an install's result), or None
    if there is no such file. Follows the hash chain and the data blocks' own chain."""
    def long(block, at):
        return struct.unpack_from(">I", adf, block * BLOCK + at)[0]
    def block_name(block):
        n = adf[block * BLOCK + 432]
        return adf[block * BLOCK + 433:block * BLOCK + 433 + n].decode("latin-1")
    b = long(ROOT, 24 + 4 * name_hash(name))
    seen = set()
    while b and b not in seen and b < BLOCKS:
        seen.add(b)
        if block_name(b).upper() == name.upper():
            if struct.unpack_from(">i", adf, b * BLOCK + 508)[0] != ST_FILE:
                return None
            size, out, d = long(b, 324), bytearray(), long(b, 16)      # file size, first data block
            while d and len(out) < size and d < BLOCKS:
                n = long(d, 12)
                out += adf[d * BLOCK + 24:d * BLOCK + 24 + min(n, DATA)]
                d = long(d, 16)
            return bytes(out[:size])
        b = long(b, 496)                                              # next in the hash chain
    return None


if __name__ == "__main__":
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    files = [(p.replace("\\", "/"), open(p, "rb").read()) for p in sys.argv[3:]]
    with open(sys.argv[1], "wb") as f:
        f.write(make(sys.argv[2], files))
