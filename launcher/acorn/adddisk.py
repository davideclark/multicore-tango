"""Add a disk image (.ssd, or .dsd: two sides) to the collection: into free slots of BEEB.MMB on the board's card, over
WiFi (the Pico's FTP server writes in place after REST), and into this launcher's copy, so the two stay the same.
acorn-tango's web/adddisk.py (at d537568) without its command line. Nothing moves and BEEB.MMB keeps its size: MMFS needs it in one piece.

A slot is free when its catalogue state is F0 (not formatted) or FF, on the card and in the copy. Beeb and Master disks go
below 511, Electron disks from 511 on. The two sides of a .dsd go into two free slots next to each other, named ...0 and
...1, between 20 and 766 and not 299-352 (the rule by which the second side is put in drive 2). The disk is written first,
read back and compared, then its catalogue entry; the card before the copy. A running Acorn is held in reset meanwhile."""
import ftplib
import io
import os
import re

from . import mmb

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
def choose(tabs, count, electron):
    """The first free slot (or pair of slots) for the machine."""
    total = len(tabs) * 511
    lo, hi = (511, total) if electron else (1, min(511, total))
    for n in range(lo, hi - count + 1):
        if all(state(tabs, n + k) in FREE for k in range(count)):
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


def plan(filename, data, electron, name, card_tabs, pc_tabs):
    ss = sides(filename, data)
    name = clean(name) if name else default_name(filename, ss[0])
    if not name:
        raise Problem("the disk needs a name")
    if card_tabs is not None and [t[16:] for t in card_tabs] != [t[16:] for t in pc_tabs]:     # not the headers: MMFS keeps defaults there
        # only the slots matter, but a difference means the two copies have gone apart: look first
        raise Problem("the card's catalogue and the PC's copy differ: not adding anything until they are the same")
    first = choose(pc_tabs, len(ss), electron)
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


def add(filename, data, electron=False, name=None, pico=None, disks=None, write=False, log=print):
    """Returns [(number, name)]."""
    pc = Local(disks)
    card = Card(pico) if pico else None
    try:
        slots = plan(filename, data, electron, name, tables(card) if card else None, tables(pc))
        for n, nm, _ in slots:
            log(f"{'adding' if write else 'would add'} {nm} as disk {n}" + (" (second side)" if n != slots[0][0] else ""))
        if write:
            if card:
                put(card, slots, log)
            put(pc, slots, log)
        return [(n, nm) for n, nm, _ in slots]
    finally:
        if card:
            card.close()
