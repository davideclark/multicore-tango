"""The Atom's titles, from the Atom Software Archive on the same card image (folder ASA in its first partition).

ASA/MNUG is the archive's menu of everything. MENU1 has the tables of names, MENU2 the titles; each title has a small program
with its number as its name, which changes to the right folder and starts it: "*CWD /ASA/MNUG", "*RUN <number>".
Files start with a 22-byte header (name, load, run address, length).
  MENU1: pointers to five tables: sort, short publishers, publishers, genres, collections. A table is a count and that many
  pointers; a publisher, genre or collection has 4 more bytes before its name.
  MENU2, per title: 2 bytes (bits 0-10 number, 11-15 genre), publisher, collections (one or more bytes with bit 7 set), name, 0.
"""
import struct

FOLDER = "/ASA/MNUG"


class Card:
    """Read files of the first (FAT16 or FAT32) partition by their 8.3 names."""

    def __init__(self, f):
        self.f = f
        f.seek(0)
        start = struct.unpack_from("<I", f.read(512), 446 + 8)[0] * 512
        f.seek(start)
        b = f.read(512)
        sector, per, reserved, fats, entries = struct.unpack_from("<HBHBH", b, 11)
        small = struct.unpack_from("<H", b, 22)[0]
        size = small or struct.unpack_from("<I", b, 36)[0]
        f.seek(start + reserved * sector)
        self.fat, self.wide = f.read(size * sector), not small
        root = start + (reserved + fats * size) * sector
        self.data, self.cluster = root + entries * 32, per * sector
        if small:
            f.seek(root)
            self.root = self._folder(f.read(entries * 32))
        else:
            self.root = self._folder(self._chain(struct.unpack_from("<I", b, 44)[0]))

    def _chain(self, c):
        out = []
        while 2 <= c < (0xFFFFFF8 if self.wide else 0xFFF8):
            self.f.seek(self.data + (c - 2) * self.cluster)
            out.append(self.f.read(self.cluster))
            c = struct.unpack_from("<I", self.fat, c * 4)[0] & 0xFFFFFFF if self.wide else struct.unpack_from("<H", self.fat, c * 2)[0]
        return b"".join(out)

    @staticmethod
    def _folder(d):
        out = {}
        for i in range(0, len(d), 32):
            e = d[i:i + 32]
            if e[0] == 0:
                break
            if e[0] != 0xE5 and not e[11] & 8:
                name, ext = e[:8].decode("latin-1").rstrip(), e[8:11].decode("latin-1").rstrip()
                out[name + ("." + ext if ext else "")] = (struct.unpack_from("<H", e, 26)[0] | struct.unpack_from("<H", e, 20)[0] << 16,
                                                          struct.unpack_from("<I", e, 28)[0])
        return out

    def folder(self, *path):
        d = self.root
        for p in path:
            d = self._folder(self._chain(d[p][0]))
        return d

    def read(self, entry):
        return self._chain(entry[0])[:entry[1]]


def index(path):
    """[{"number", "title", "publisher", "genre", "collections"}], empty when the image has no Atom archive."""
    if not path.lower().endswith(".img"):
        return []
    with open(path, "rb") as f:
        card = Card(f)
        if "ASA" not in card.root:
            return []
        menu = card.folder("ASA", "MNUG")
        names, titles = card.read(menu["MENU1"]), card.read(menu["MENU2"])[22:]
    base = struct.unpack_from("<H", names, 16)[0]
    names = names[22:]
    word = lambda a: struct.unpack_from("<H", names, a)[0]

    def table(i):
        at = word(2 * i) - base
        starts = [word(at + 2 + 2 * k) - base + 4 for k in range(word(at))]
        return [names[s:names.index(0, s)].decode("latin-1") for s in starts]
    publishers, genres, collections = table(2), table(3), table(4)
    out, p = [], 0
    while p < len(titles):
        head, publisher = struct.unpack_from("<HB", titles, p)
        p += 3
        groups = []
        while titles[p] & 0x80:
            groups.append(collections[titles[p] & 0x7F])
            p += 1
        end = titles.index(0, p)
        number = head & 0x7FF
        if str(number) in menu:
            out.append({"number": number, "title": titles[p:end].decode("latin-1").strip(), "publisher": publishers[publisher],
                        "genre": genres[head >> 11], "collections": groups})
        p = end + 1
    return out
