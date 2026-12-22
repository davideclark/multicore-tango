"""The launcher's titles, made from the disk collection itself (nothing copyrighted is kept in the repo).

Beeb games: D.GAMES on disk 0, the index of the collection's own Beeb menu. It is packed, four bits at a time, low half
first: 0 = next letter table, 1 = end of the word. 65 pages; each page has a publisher pointer per title (bit 15 = last),
the titles, the page's number (2 bytes), 3 bytes per title (disk pointer, flags) and the program names.
  disk pointer bit 15: no program name, it is the title's first 7 letters
  flags bits 0-5: 0 = machine code (*RUN), else BASIC: bits 0-4 count from 1 in a table of PAGE addresses (two digits each, from F8
  in D.GAMES: 1 = &1900, 4 = &1100, ...), which the Beeb's menu sets before CHAIN (Mr Ee calls code at a fixed place behind its
  program), or before *EXEC with bit 5; bit 6: the disk's second side; bit 7: a one-sided disk.
Electron games: GAMDATA on disks 811, 513 and 511, plain text: title,publisher,disk name.
Atom titles: the Atom Software Archive on the same card (atom.py).
Everything else: the disks neither index uses.
"""
import re

from . import atom
from . import mmb

TABLES = ("\0\1EAROTSN ILDCMU", "\0BPGHFK1YWV-ZX2J", "\0Q30'4_7!&859.*6", "\0/:$+?")
PAGES = 0xF8 - 2                                   # the PAGE table in D.GAMES, counted from 1
POOL = 0x122                                       # pointers in D.GAMES count from here


def _word(d, p):
    n, s, t = p * 2, "", 0
    while True:
        c = d[n >> 1] >> 4 if n & 1 else d[n >> 1] & 15
        n += 1
        if c == 0:
            t += 1
            if t >= len(TABLES):
                raise ValueError("D.GAMES: not the expected format")
        elif t == 0 and c == 1:
            return s, (n + 1) >> 1
        else:
            s += TABLES[t][c]
            t = 0


def beeb_index(d):
    """[(title, publisher, disk, side, program or None, flags)]"""
    out = []
    for page in range(d[0]):
        p = (d[0x10 + page] | d[0x10 + d[0] + page] << 8) + POOL
        publishers, titles = [], []
        while True:
            w = d[p] | d[p + 1] << 8
            p += 2
            publishers.append(_word(d, (w & 0x7FFF) + POOL)[0])
            if w & 0x8000:
                break
        for _ in publishers:
            s, p = _word(d, p)
            titles.append(s)
        p += 2
        records = [d[p + 3 * i:p + 3 * i + 3] for i in range(len(titles))]
        p += 3 * len(titles)
        for title, publisher, r in zip(titles, publishers, records):
            program = None
            if not r[0] & 0x80:
                program, p = _word(d, p)
            disk = _word(d, ((r[0] & 0x7F) << 8 | r[1]) + POOL)[0]
            out.append((title, publisher, disk, r[2] >> 6 & 1, program, r[2]))
    return out


SMALL = {"of", "the", "and", "in", "at", "to", "a", "for", "on", "from", "or"}
ROMAN = {"II", "III", "IV", "VI", "VII", "VIII", "IX", "XOR"}
NAMES = {"BBC", "IJK", "CDS", "CRL", "DACC", "PSS", "CSL", "CSM", "ASP", "ATM", "AVS", "MP", "MRJ", "MRM", "LVL", "OIC", "ISP", "BP", "TSB",
         "US", "SU", "SW", "TE", "JC", "DL", "DW", "DD", "DK", "RH", "CY"}


def nice(s, publisher=False):
    """The index is all capitals; '_' is its number sign."""
    out = []
    for i, w in enumerate(re.sub(r"\s*_\s*", " ", s).split()):
        if re.fullmatch(r"\d+(ST|ND|RD|TH)", w):
            out.append(w.lower())
        elif w in ROMAN or re.fullmatch(r"\([A-Z]{1,2}\)|AGD", w) or (publisher and w in NAMES) or re.search(r"\d", w):
            out.append(w)
        elif i and w.lower() in SMALL:
            out.append(w.lower())
        else:
            out.append(re.sub(r"(^|[-.(&*/+])([a-z])", lambda m: m[1] + m[2].upper(), w.lower()))
    return " ".join(out)


def same(name):
    """The index has '-' where a few disks have '_'."""
    return name.upper().replace("_", "-")


class Library:
    def __init__(self, path, added=None):
        """added: {disk number: {"machine": ...}} of the disks the Add disk page put in (web/added.json): they go into
        their machine's games list."""
        self.disks = {c["n"]: c for c in mmb.collection(path)}
        self.titles = {}
        byname = {}
        for n, c in self.disks.items():
            byname.setdefault(c["name"].upper(), n)
            c["second"] = None
        # the second side of a disk is a disk of its own in the collection: "...-0"/"-1" (Beeb), "...0"/"...2" (Electron)
        for n, c in self.disks.items():
            name, after = c["name"].upper(), self.disks.get(n + 1)
            if after and name.endswith("0") and after["name"].upper() in (name[:-1] + "1", name[:-1] + "2") and 20 <= n <= 766 \
                    and not (299 <= n <= 352):
                c["second"], after["first"] = n + 1, n
            elif after and name == "BAD APPLE" and after["name"].upper() == "BAD APPLE 2":       # added by tools/bad_apple.py
                c["second"], after["first"] = n + 1, n
        self.problems = []
        self._beeb(path, byname)
        self._electron(path, byname)
        self._atom(path)
        for n, a in sorted((added or {}).items(), key=lambda x: int(x[0])):
            n = int(n)
            c = self.disks.get(n)
            if c is None or c.get("first") is not None:     # gone, or the second side of one
                continue
            machine = a.get("machine", self.disk_machine(n, c))
            self._add("electron" if machine == "electron" else "beeb", f"added{n}", c["name"] or f"Disk {n}", "", n, None, None, machine)
            self.titles[next(reversed(self.titles))]["added"] = True
        used = {t["disk"] for t in self.titles.values()} - {None}
        for n, c in self.disks.items():
            first = c.get("first", n)
            if n not in used and first not in used and c.get("second") not in used:
                self._add("more", f"disk{n}", c["name"] or f"Disk {n}", "", n, None, None, self.disk_machine(n, c))
            self._add("disks", f"disk{n}", c["name"] or f"Disk {n}", "", n, None, None, self.disk_machine(n, c))

    def _add(self, section, key, title, publisher, disk, program, how, machine, page=None):
        k = f"{section}/{key}"
        while k in self.titles:
            k += "+"
        c = self.title_letter(title)
        self.titles[k] = {"id": k, "section": section, "title": title, "publisher": publisher, "disk": disk, "program": program,
                          "how": how, "page": page, "machine": machine, "note": "", "folder": c}

    @staticmethod
    def disk_machine(n, c):
        """From disk 511 on the collection is for the Electron (Elite on 912 crashes on a Beeb)."""
        return "electron" if n >= 511 or "ELK" in c["name"].upper() else "beeb"

    @staticmethod
    def title_letter(title):
        c = title[:1].upper()
        return c if "A" <= c <= "Z" else "0-9"

    def _beeb(self, path, byname):
        index = mmb.read_file(path, 0, "D.GAMES")
        for title, publisher, disk, side, program, flags in beeb_index(index):
            n = byname.get(f"{disk}-{side}") if not flags & 0x80 else None
            n = n if n is not None else byname.get(disk)
            if n is None:
                self.problems.append(f"{title}: no disk {disk}")
                continue
            want = same(program or title[:7])
            files = self.disks[n]["files"]
            hit = next((f for f in files if want in (same(f["name"]), same(f["name"][2:]))), None)
            # the index cuts a few names short
            hit = hit or next((f for f in files if want.split(".")[-1] and f["name"][2:].upper().startswith(want.split(".")[-1][:6])), None)
            if hit is None:
                self.problems.append(f"{title}: no program {want} on {self.disks[n]['name']}")
            # a few BASIC programs are marked as machine code
            entry = flags & 0x1F or (1 if hit and hit["basic"] and hit["exec"] >= 0x8000 else 0)
            page = int(index[PAGES + 2 * entry:PAGES + 2 * entry + 2], 16) << 8 if entry else None
            self._add("beeb", f"{title}|{disk}", nice(title), nice(publisher, True), n, hit["name"] if hit else None,
                      ("exec" if flags & 0x20 else "chain" if entry else "run") if hit else None, "electron" if "ELECTRON" in title else "master" if re.search("MASTER.* VERSION", title) else "beeb", page)

    def _electron(self, path, byname):
        seen = set()
        for source in (811, 513, 511):
            if source not in self.disks:
                continue
            for line in mmb.read_file(path, source, "$.GAMDATA").decode("latin-1").split("\r\n"):
                parts = line.split(",")
                if len(parts) < 3:
                    continue
                title, publisher, disk = ",".join(parts[:-2]).strip(), parts[-2].strip(), parts[-1].strip().upper()
                if (title.upper(), disk) in seen:
                    continue
                seen.add((title.upper(), disk))
                if disk not in byname:
                    self.problems.append(f"{title}: no disk {disk}")
                    continue
                self._add("electron", f"{title}|{disk}", title, publisher, byname[disk], None, None, "electron")

    def _atom(self, path):
        for a in atom.index(path):
            key = f"atom/{a['number']}"
            publisher = "" if a["publisher"] == "???" else nice(a["publisher"], True)
            title = nice(a["title"])
            self.titles[key] = {"id": key, "section": "atom", "title": title, "publisher": publisher, "disk": None, "program": str(a["number"]),
                                "how": "atom", "machine": "atom", "note": "", "folder": self.title_letter(title),
                                "genre": a["genre"].capitalize(), "collections": a["collections"]}

    SECTIONS = (("beeb", "Beeb games"), ("electron", "Electron games"), ("atom", "Atom"), ("more", "Demos, magazines and more"), ("disks", "All disks"))

    def sections(self):
        order = lambda t: (t["folder"] != "0-9", t["title"].lower()) if t["section"] != "disks" else t["disk"]
        return [{"id": s, "name": name, "titles": sorted((t for t in self.titles.values() if t["section"] == s), key=order)}
                for s, name in self.SECTIONS]


if __name__ == "__main__":
    import sys
    lib = Library(sys.argv[1])
    for s in lib.sections():
        print(s["name"], len(s["titles"]))
    print(*lib.problems, sep="\n")
