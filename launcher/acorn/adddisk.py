"""Add a disk image (.ssd, or .dsd: two sides) to the collection on the board's card, over WiFi (the Pico's FTP server writes in place
after REST), and its records to the card's title list. The card alone counts. Nothing moves and BEEB.MMB keeps its size: MMFS needs
it in one piece.

A slot is free when its catalogue state is F0 (not formatted) or FF and the list has no such disk. Beeb and Master disks go
below 511, Electron disks from 511 on. The two sides of a .dsd go into two free slots next to each other, named ...0 and
...1, between 20 and 766 and not 299-352 (the rule by which the second side is put in drive 2).
Order: a record marked "adding" takes the slot (another launcher then gets the next one), the disk is written, read back and compared,
then its catalogue entry, then the finished records. If that is cut off, finish() goes on from what is there."""
import ftplib
import io
import os
import re
import time

from . import cardlist, instructions, mmb, records

TRACK = 2560
FREE = (0xF0, 0xFF)


class Problem(Exception):
    pass


# ---------------------------------------------------------------- the image
def sides(filename, data):
    """[(side bytes, padded to a disk)] of an .ssd or .dsd."""
    ext = os.path.splitext(filename)[1].lower()
    if ext == ".ssd":
        if len(data) > mmb.DISK:
            raise Problem(f"{filename}: {len(data)} bytes, more than a disk holds ({mmb.DISK})")
        out = [data]
    elif ext == ".dsd":
        if len(data) > 2 * mmb.DISK:
            raise Problem(f"{filename}: {len(data)} bytes, more than two sides hold")
        a, b = bytearray(), bytearray()
        for t in range(0, len(data), 2 * TRACK):
            a += data[t:t + TRACK]
            b += data[t + TRACK:t + 2 * TRACK]
        out = [bytes(a), bytes(b)]
    else:
        raise Problem(f"{filename}: not an .ssd or .dsd")
    out = [s.ljust(mmb.DISK, b"\0") for s in out]
    if mmb.catalogue(out[0])["files"] == [] and not any(out[0][:512]):
        raise Problem(f"{filename}: no DFS catalogue on it")
    return out


def default_name(filename, side):
    """The disk's own title, else the file's name."""
    title = mmb.catalogue(side)["title"]
    return clean(title or os.path.splitext(os.path.basename(filename))[0])


def clean(name):
    name = re.sub(r"[^ -~]", "", name).strip()
    return re.sub(r" +", " ", name)


# ---------------------------------------------------------------- where the collection is
class Local:
    """BEEB.MMB on the PC, or inside a card image."""

    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            self.offset, self.size = mmb.in_image(f) if path.lower().endswith(".img") else (0, f.seek(0, 2))
        self.where = f"the PC's copy ({os.path.basename(path)})"

    def read(self, at, n):
        with open(self.path, "rb") as f:
            f.seek(self.offset + at)
            return f.read(n)

    def write(self, at, data):
        if at + len(data) > self.size:
            raise Problem("would write past the end of BEEB.MMB")
        with open(self.path, "r+b") as f:
            f.seek(self.offset + at)
            f.write(data)


class Card:
    """BEEB.MMB on the board's card, through the Pico's FTP server."""

    def __init__(self, host):
        try:
            self.ftp = ftplib.FTP(host, timeout=30)
            self.ftp.login()
            self.ftp.voidcmd("TYPE I")
            self.size = self.ftp.size("BEEB.MMB")
        except (OSError, ftplib.Error) as e:
            raise Problem(f"the card over WiFi ({host}): {e}")
        if not self.size:
            raise Problem("no BEEB.MMB on the card")
        self.where = "the card"

    def read(self, at, n):
        buf = io.BytesIO()
        conn = self.ftp.transfercmd("RETR BEEB.MMB", rest=at)
        try:
            while buf.tell() < n:
                d = conn.recv(min(65536, n - buf.tell()))
                if not d:
                    break
                buf.write(d)
        finally:
            conn.close()
        try:
            self.ftp.voidresp()                 # 426 when stopped early: expected
        except ftplib.Error:
            pass
        if buf.tell() < n:
            raise Problem(f"the card: read {buf.tell()} of {n} bytes at {at}")
        return buf.getvalue()

    def write(self, at, data):
        if at + len(data) > self.size:
            raise Problem("would write past the end of BEEB.MMB")
        try:
            self.ftp.storbinary("STOR BEEB.MMB", io.BytesIO(data), rest=at)
        except ftplib.Error as e:
            raise Problem(f"the card: write at {at}: {e}")
        if self.ftp.size("BEEB.MMB") != self.size:
            raise Problem("the card: BEEB.MMB changed its size: stop and look")

    def close(self):
        try:
            self.ftp.quit()
        except (OSError, ftplib.Error):
            pass


def tables(c):
    parts = min(16, c.size // mmb.PART)     # only whole parts: a slot must lie inside the file
    return [c.read(p * mmb.PART, 0x2000) for p in range(parts)]


def state(tabs, n):
    t = tabs[n // 511]
    return t[16 + 16 * (n % 511) + 15]


def entry_at(n):
    return n // 511 * mmb.PART + 16 + 16 * (n % 511)


def disk_at(n):
    return n // 511 * mmb.PART + 0x2000 + n % 511 * mmb.DISK


# ---------------------------------------------------------------- the plan
def choose(tabs, count, electron, taken=()):
    """The first free slot (or pair of slots) for the machine."""
    total = len(tabs) * 511
    lo, hi = (511, total) if electron else (1, min(511, total))
    for n in range(lo, hi - count + 1):
        if all(state(tabs, n + k) in FREE and n + k not in taken for k in range(count)):
            if count == 2 and not (20 <= n <= 766 and not 299 <= n <= 352):
                continue
            return n
    raise Problem(f"no {'pair of free slots' if count == 2 else 'free slot'} for the {'Electron' if electron else 'BBC Micro'}")


def names_for(name, count):
    if count == 1:
        n = name[:12]
        return [n]
    base = name[:11]
    return [base + "0", base + "1"]


def plan(filename, data, electron, name, tabs, taken=()):
    ss = sides(filename, data)
    name = clean(name) if name else default_name(filename, ss[0])
    if not name:
        raise Problem("the disk needs a name")
    first = choose(tabs, len(ss), electron, taken)
    return [(first + k, nm, s) for k, (nm, s) in enumerate(zip(names_for(name, len(ss)), ss))]


def entry(name):
    return name.encode("latin-1")[:12].ljust(12, b"\0") + b"\0\0\0\x0f"


def put(c, slots, log):
    for n, name, side in slots:
        if state(tables(c), n) not in FREE:
            raise Problem(f"{c.where}: slot {n} is no longer free")
        c.write(disk_at(n), side)
        if c.read(disk_at(n), len(side)) != side:
            raise Problem(f"{c.where}: disk {n} reads back different")
        c.write(entry_at(n), entry(name))
        log(f"{c.where}: disk {n} = {name}")


def taken(lib):
    return {t["rec"]["entry"] for t in lib.titles.values() if t["rec"]["section"] == "disks"}


def _disks(slots):
    """The sides as the collection's code knows disks."""
    out = [mmb.contents(n, nm, side) for n, nm, side in slots]
    if len(out) == 2:
        out[0]["second"], out[1]["first"] = out[1]["n"], out[0]["n"]
    return out


def add(lib, card, filename, data, electron=False, name=None, log=print):
    """lib: the title list (cardlist.AcornCard), in writing(). Returns the new title's id."""
    machine = "electron" if electron else "beeb"
    mark = {"file": filename, "day": time.strftime("%Y-%m-%d")}
    lib.sync()
    for attempt in range(4):
        slots, given = plan(filename, data, electron, name, tables(card), taken(lib)), []
        try:
            for n, nm, _ in slots:
                rec = {"title": nm, "entry": n, "section": "disks", "folder": records.letter("disks", nm, n), "profile": machine,
                       "name": nm, "added": mark, "adding": True}
                if len(slots) == 2:
                    rec.update({"second": n + 1} if n == slots[0][0] else {"first": n - 1})
                lib.put(rec, None, 0, say=lambda line: None)
                given.append(n)
            break
        except cardlist.Changed:                            # another launcher has just taken it
            lib.sync()
            for n in given:
                _drop(lib, n)
            if attempt == 3:
                raise Problem("another device keeps taking the free slots")
    for n, nm, _ in slots:
        log(f"adding {nm} as disk {n}")
    put(card, slots, log)
    return _records(lib, slots, machine, mark, log)


def _drop(lib, n):
    letter, rev, _ = lib.record_for({"section": "disks", "entry": n})
    lib.remove({"section": "disks", "entry": n, "lib_letter": letter, "lib_rev": rev})


def _records(lib, slots, machine, mark, log):
    disks, bytes_ = _disks(slots), {n: side for n, _, side in slots}

    def read(n, name):
        f = next(f for d in disks if d["n"] == n for f in d["files"] if f["name"] == name)
        return bytes_[n][f["at"]:f["at"] + f["size"]]
    d = disks[0]
    title = d["name"][:-1] if len(disks) == 2 else d["name"]
    try:
        text = instructions.find(read, disks, {"title": title, "program": None, "disk": d["n"]}, [])
    except Exception:                                       # an odd disk: then without
        text = ""
    entry = lib.newentry("electron" if machine == "electron" else "beeb")
    rec = {"title": title, "entry": entry, "section": "electron" if machine == "electron" else "beeb", "folder": records.letter("beeb", title, None),
           "profile": machine, "disk": d["n"], **records.starts(d), **({"instructions": text} if text else {}), "added": mark}
    lib.put(rec, None, 0, say=lambda line: None)
    for x in disks:
        letter, rev, old = lib.record_for({"section": "disks", "entry": x["n"]})
        old = {k: v for k, v in old.items() if k not in ("adding", "first", "second")}
        lib.put({**old, **records.disk_fields(x)}, letter, rev, say=lambda line: None)
    log(f"{title} is in the list")
    return f"{rec['section']}/{entry}"


def unfinished(lib):
    """[[disk numbers]] whose adding was cut off."""
    recs = {t["rec"]["entry"]: t["rec"] for t in lib.titles.values() if t["rec"]["section"] == "disks" and t["rec"].get("adding")}
    return [[n] + ([r["second"]] if r.get("second") in recs else []) for n, r in sorted(recs.items()) if r.get("first") not in recs]


def finish(lib, card, numbers, log=print):
    """Goes on with a disk that was cut off: into the list if it is whole on the card, else its slot is given back. Its title's id, or None."""
    lib.sync()
    recs = [lib.record_for({"section": "disks", "entry": n})[2] for n in numbers]
    tabs = tables(card)
    if recs[0].get("second") in (None, *numbers) and all(state(tabs, n) in mmb.FORMATTED for n in numbers):
        slots = [(n, r["name"], card.read(disk_at(n), mmb.DISK)) for n, r in zip(numbers, recs)]
        return _records(lib, slots, recs[0]["profile"], recs[0]["added"], log)
    for n in numbers:
        _drop(lib, n)
        log(f"slot {n} is free again")
    return None
