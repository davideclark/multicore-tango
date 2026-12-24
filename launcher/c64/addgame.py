"""Games onto the card's C64 folder and off it: what is in a downloaded file, and the copying.

A new file goes to the card as PART, is read back, and only then gets its name: a connection that drops leaves no half game,
and as the card's rename refuses a name that exists, nothing is ever overwritten. A game that is removed is copied to the PC first."""
import contextlib
import ftplib
import io
import os
import re
import time
import zipfile

MOST_IN = 64 << 20              # a download
MOST_FILE = 2 << 20             # one game file; the largest kind, an EasyFlash cartridge, is about 1 MB
MOST_FOUND = 40
PART = "adding.tmp"             # not a game's ending, so no list shows it
TRIES, WAIT_S = 4, 2
CARTRIDGES = {0, 1, 3, 4, 5, 7, 8, 9, 10, 13, 15, 17, 18, 19, 20, 21, 22, 28, 32, 33, 36, 43, 54, 57, 60, 83, 85, 99}     # C64Nano's src/cartridge.sv
D64 = {174848: 0, 175531: 0, 196608: 0, 197376: 0}      # 35 or 40 tracks, each without and with error bytes
NAME = re.compile(r"[A-Za-z0-9!&'(),+_-]([A-Za-z0-9 !&'(),.+_-]{0,58}[A-Za-z0-9!&'()+_-])?")   # the card's names are not Unicode
DEVICES = re.compile(r"(con|prn|aux|nul|com\d|lpt\d)(\..*)?", re.I)


class Problem(RuntimeError):
    pass


def wrong(ext, data):
    """What is wrong with a file of this kind; "" if it looks right."""
    if ext == "crt":
        if data[:16] != b"C64 CARTRIDGE   " or len(data) < 0x50 or b"CHIP" not in data[0x20:0x110]:
            return "not a C64 cartridge file"
        kind = int.from_bytes(data[0x16:0x18], "big")
        return "" if kind in CARTRIDGES else f"a cartridge of type {kind}, which this C64 can't run"
    if ext == "d64":
        return "" if len(data) in D64 else f"not a whole 1541 disk ({len(data)} bytes)"
    if ext == "g64":
        return "" if data[:8] == b"GCR-1541" else "not a G64 disk"
    return "" if 2 < len(data) <= 65538 else "too short or too long for a program"


def title(name):
    """A game's name out of a file's: ouch_run_v1.2 -> Ouch Run"""
    t = re.sub(r"[^A-Za-z0-9!&'(),.+-]+", " ", name)
    t = re.sub(r"[ -]v?\d+(\.\d+)+$", "", t.strip(), flags=re.I).strip(" .,")[:50].strip(" .,")
    return (t.title() if t == t.lower() else t) or "Game"


def look(name, data):
    """A downloaded file -> [{"from", "title", "ext", "size", "problem", "data"}], the files in it that a C64 can use."""
    name = name.replace("\\", "/").rpartition("/")[2]
    if name.lower().endswith(".zip"):
        try:
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                inside = [i for i in z.infolist() if not i.is_dir() and _ext(i.filename) and "__MACOSX" not in i.filename]
                if len(inside) > MOST_FOUND:
                    raise Problem(f"{len(inside)} games in one zip: unpack it and add the ones you want")
                files = []
                for i in inside:
                    with z.open(i) as f:                # (the size a zip states can be wrong)
                        files.append((i.filename.rpartition("/")[2], f.read(MOST_FILE + 1)))
        except Problem:
            raise
        except Exception as e:                          # damaged, encrypted, an unknown packing
            raise Problem(f"this zip can't be read: {e}")
    else:
        files = [(name, data)] if _ext(name) else []
    if not files:
        raise Problem("no .crt, .d64, .g64 or .prg file in it")
    return [{"from": n, "title": title(n.rpartition(".")[0]), "ext": _ext(n), "size": len(d), "data": d,
             "problem": "too large for a C64 game" if len(d) > MOST_FILE else wrong(_ext(n), d)} for n, d in files]


def _ext(name):
    e = name.rpartition(".")[2].lower()
    return e if e in ("crt", "d64", "g64", "prg") else ""


def check_name(name):
    if not NAME.fullmatch(name) or DEVICES.fullmatch(name):
        raise Problem(f'"{name}" can\'t be a name here: use letters, numbers, spaces and - \' ! & ( ), up to 60')


class Card:
    """The folder over FTP. connect() gives a session that is logged in; it raises while an Acorn runs."""

    def __init__(self, connect, folder):
        self.connect, self.folder = connect, folder

    @contextlib.contextmanager
    def _ftp(self):
        f = self.connect()
        try:
            yield f
        finally:
            f.close()

    def _retry(self, work):
        for left in reversed(range(TRIES)):
            try:
                with self._ftp() as f:
                    return work(f)
            except ftplib.error_perm as e:              # an answer, not a fault of the line
                raise Problem(f"the card refused it: {e}")
            except (OSError, EOFError, ftplib.Error) as e:
                if not left:
                    raise Problem(f"the connection to the board failed: {e or type(e).__name__}")
                time.sleep(WAIT_S)

    def read(self, name):
        def work(f):
            got = io.BytesIO()
            f.retrbinary(f"RETR {self.folder}/{name}", got.write)
            return got.getvalue()
        return self._retry(work)

    def make(self):
        """The folder, if it isn't there yet."""
        parts = self.folder.split("/")
        with self._ftp() as f:
            for i in range(len(parts)):
                with contextlib.suppress(ftplib.error_perm):    # it is there
                    f.mkd("/".join(parts[:i + 1]))

    def delete(self, name):
        with self._ftp() as f, contextlib.suppress(ftplib.error_perm):         # gone already
            f.delete(f"{self.folder}/{name}")

    def move(self, name, folder):
        """To another folder of the card; False if it has one of this name."""
        with self._ftp() as f:
            try:
                f.rename(f"{self.folder}/{name}", f"{folder}/{name}")
                return True
            except ftplib.error_perm:
                return False

    def add(self, name, data):
        part = f"{self.folder}/{PART}"
        for _ in range(2):
            self._retry(lambda f: f.storbinary(f"STOR {part}", io.BytesIO(data)))
            if self.read(PART) == data:
                break
        else:
            raise Problem(f"{name} doesn't read back right from the card: not added")
        with self._ftp() as f:                          # once: after a lost answer a second try would see its own file
            try:
                f.rename(part, f"{self.folder}/{name}")
            except ftplib.error_perm:
                raise Problem(f"the card didn't take the name {name}: is there one already?")

    def remove(self, name, keep):
        """keep: the folder on the PC that gets the copy."""
        data = self.read(name)
        if self._retry(lambda f: f.size(f"{self.folder}/{name}")) != len(data):
            raise Problem(f"{name} didn't arrive whole on this PC: left on the card")
        os.makedirs(keep, exist_ok=True)
        base, _, ext = name.rpartition(".")
        n, path = 1, os.path.join(keep, name)
        while os.path.exists(path):
            with open(path, "rb") as f:
                if f.read() == data:
                    break
            n += 1
            path = os.path.join(keep, f"{base} ({n}).{ext}")
        else:
            with open(path, "xb") as f:
                f.write(data)
        with self._ftp() as f:
            try:
                f.delete(f"{self.folder}/{name}")
            except ftplib.error_perm as e:
                raise Problem(f"the card didn't let {name} go: {e}")
