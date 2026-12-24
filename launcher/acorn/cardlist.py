"""The Acorn title list on the board's card (docs/card-format-acorn.md), as this launcher sees it.

The copy of the list is in launcher/data/acorn/cache/<board>/; reading and changing work as for the Amiga's list (../amiga/cardlib.py).
A change is shown at once and kept in pending.json until the card has it: usually a second or two. It waits while the board is off, or an
Atom runs (a write restarts the Atom): then until Play, another machine or "Save now". If another launcher changed the same thing
meanwhile, theirs stays and the user is told."""
import contextlib
import ftplib
import hashlib
import json
import os
import re
import shutil
import threading
import time

from .. import board, paths
from ..amiga import cardlib, ftp_put, librecord, pictures, titlepics

STAGED = os.path.join(paths.ACORN_DATA, "card", "Launcher", "acorn")        # as make_list.py made it on this PC
SCREEN = ["shot-s.jpg", "shot-l.jpg", "icon-s.565", "icon-l.565"]
SYNC_S = 30                                                 # how often an open page looks for others' changes
RETRY_S = 20
Changed = cardlib.Changed
FAULTS = (OSError, EOFError, RuntimeError, ftplib.Error)     # the board is off, busy or changing: later


def save(path, what):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".new", "w", encoding="utf-8", newline="\n") as f:
        json.dump(what, f, indent=1, ensure_ascii=False)
    os.replace(path + ".new", path)


def sizes(data):
    """A picture in the sizes of the phones and the small screens; the same as the Amiga's screenshots."""
    files = {"shot-phone.jpg": librecord._jpeg(data, librecord.PHONE_SHOT)}
    for name, box, enlarge, quality in titlepics.SIZES["shot"]:
        files[name] = titlepics._jpeg(data, box, enlarge, quality)
    files["icon-s.565"] = titlepics.rgb565(titlepics._icon(data, titlepics.ICON))
    files["icon-l.565"] = titlepics.rgb565(titlepics._icon(data, titlepics.ICON_L))
    return files


def kind(data):
    return "webp" if data[:4] == b"RIFF" else "png" if data[:4] == b"\x89PNG" else "jpg"


class AcornCard(cardlib.CardLib):
    remote, key_re = "/Launcher/acorn", re.compile(r"^(beeb|electron|atom|disks)/([0-9A-Z])$")
    command = "lib acorn"
    extra = ("favorites.txt",)

    def __init__(self, pico, host):
        self.pico, self.host = pico, host
        self.dir = os.path.join(paths.ACORN_DATA, "cache", host)
        self.seed, self.old = STAGED, None
        self.own = os.path.join(paths.ACORN_DATA, "pictures")           # the user's pictures, until the card has them
        self.lock = threading.RLock()
        self.version, self.checked, self.built, self._ip = None, 0, None, None
        self.backup_dir = os.path.join(paths.ACORN_DATA, "backup", host)
        self.nas_dir = os.path.join(cardlib.NAS, host + "-acorn")
        self._backup_lock = threading.Lock()
        self._how = threading.local()                       # .write, .force: what this thread is doing to the card
        self.pictures = pictures.Pictures(self._ftp, lambda ftp, rel: pictures.read(ftp, f"{self.remote}/{rel}"), self._write, pico.job.locked)
        self._stamps = None
        self.pending_path = os.path.join(self.dir, "pending.json")
        self.pending = []                                   # [{"id", "field", "value", "base"}]
        if os.path.exists(self.pending_path):
            with open(self.pending_path, encoding="utf-8") as f:
                self.pending = json.load(f)
        self.plock = threading.RLock()                      # pending and titles
        self.flock = threading.Lock()                       # one save at a time
        self.why, self.told, self.changes = "", [], 0       # why the pending ones wait; what the user should hear; counts up
        self.saving, self.want, self.wake = False, False, threading.Event()
        self.titles, self.favourites, self.system_ = {}, [], {}
        self._first_copy()
        self.load()
        threading.Thread(target=self._work, daemon=True).start()

    def _first_copy(self):
        """Before the first look at the card: the list as it was made here, without its pictures (media() finds them)."""
        if self.available() or not os.path.exists(os.path.join(STAGED, "version.txt")):
            return
        with open(os.path.join(STAGED, "version.txt"), encoding="utf-8") as f:
            keys = self._parse_versions(f.read())[1]
        for rel in [k + ".txt" for k in keys] + ["system.json", "favorites.txt", "version.txt"]:
            with open(os.path.join(STAGED, *rel.split("/")), "rb") as f:
                self._write(rel, f.read())

    # ---- the way to the card
    @contextlib.contextmanager
    def writing(self, force=False):
        """In this thread the card is written; force: also when that restarts the Acorn that runs."""
        self._how.write, self._how.force = True, force
        try:
            yield
        finally:
            self._how.write = self._how.force = False

    def _may(self):
        self.pico.require_card(getattr(self._how, "write", False), getattr(self._how, "force", False))

    def _ftp(self):
        self._may()
        for fresh in (False, True):
            try:
                return ftp_put.connect(self.pico.addr(fresh=fresh), check=lambda: None)
            except OSError:
                if fresh:
                    raise

    def _send(self, line, timeout):
        return self.pico.card_command(line, timeout, getattr(self._how, "write", False), getattr(self._how, "force", False))

    # ---- reading
    def sync(self):
        with self.lock:
            new = super().sync()
            reply = self._send("fav acorn", 15)
            if not any(l.startswith("OK") for l in reply):
                raise RuntimeError("the Pico needs an update for the Acorn list")
            favs = [l.split()[1] for l in reply if l.startswith("fav ")]
            if new or favs != self._favs():
                self._write("favorites.txt", "".join(f + "\n" for f in favs).encode())
                new = True
        if new:
            self.load()
        return new

    def _favs(self):
        p = os.path.join(self.dir, "favorites.txt")
        if not os.path.exists(p):
            return []
        with open(p, encoding="utf-8") as f:
            return f.read().split()

    def load(self):
        """The titles from the copy, with what isn't saved yet on top."""
        with self.lock, self.plock:
            self.built = self._local_versions()[0]
            self.system_ = self.system()
            titles = {f"{sec}/{entry}": {"id": f"{sec}/{entry}", "letter": letter, "rev": rev, "rec": rec}
                      for sec, letter, entry, rev, rec in self.records()}
            favs = self._favs()
            for c in self.pending:
                if c["field"] == "fav":
                    favs = [f for f in favs if f != c["id"]] + ([c["id"]] if c["value"] else [])
                elif c["id"] in titles:
                    if c["field"] == "media":
                        titles[c["id"]]["own"] = c["value"]
                    else:
                        self._set(titles[c["id"]]["rec"], c["field"], c["value"])
            self.titles, self.favourites = titles, favs
            self.changes += 1

    @staticmethod
    def _set(rec, field, value):
        rec.pop(field, None)
        if value:
            rec[field] = value

    def media(self, rel):
        """A picture's file here; pictures.Pending while it comes from the card. The copy made on this PC does as long as it is
        the same picture."""
        if ".." in rel.split("/") or not rel.startswith("media/"):
            return None
        p = os.path.join(self.dir, *rel.split("/"))
        if os.path.exists(p):
            return p
        s = os.path.join(STAGED, *rel.split("/"))
        if os.path.exists(s) and self._staged_stamp("/".join((rel.split("/")[1], rel.split("/")[3]))):
            return s
        return p if self.pictures.get(rel) else None

    def _staged_stamp(self, tid):
        if self._stamps is None:
            stamps = {}
            for d in ("beeb", "electron", "atom", "disks"):
                for name in os.listdir(os.path.join(STAGED, d)) if os.path.isdir(os.path.join(STAGED, d)) else ():
                    with open(os.path.join(STAGED, d, name), encoding="utf-8") as f:
                        for line in f:
                            e, _, rec = line.split("\t", 2)
                            stamps[f"{d}/{e}"] = (json.loads(rec).get("media") or {}).get("stamp")
            self._stamps = stamps
        t = self.titles.get(tid)
        return bool(t) and self._stamps.get(tid) == (t["rec"].get("media") or {}).get("stamp", 0)

    # ---- changing
    def change(self, tid, field, value):
        """One field of a title (or "fav", or "media": the name of a file in self.own, "" = no picture, None = the original)."""
        with self.plock:
            if tid not in self.titles:
                raise ValueError("no such title")
            old = next((c for c in self.pending if (c["id"], c["field"]) == (tid, field)), None)
            base = old["base"] if old else self._now(tid, field)
            self.pending = [c for c in self.pending if c is not old]
            if field == "media" or (value or None) != (base or None):
                self.pending.append({"id": tid, "field": field, "value": value, "base": base})
            save(self.pending_path, self.pending)
        self.load()
        self.wake.set()

    def _now(self, tid, field, rec=None):
        """What the card has, as far as this copy knows."""
        if field == "fav":
            return tid in self._favs()
        rec = rec or self.titles[tid]["rec"]
        return (rec.get("media") or {}).get("stamp") if field == "media" else rec.get(field)

    def flush(self, force=False):
        """Saves what is waiting. True: nothing waits any more. force: even if that restarts the Atom."""
        with self.flock:
            if not self.pending:
                return True
            try:
                with self.writing(force):
                    self._may()
                    self.sync()
                    for tid in dict.fromkeys(c["id"] for c in list(self.pending)):
                        self._save(tid)
                self.why = ""
            except board.AcornRuns:
                self.why = "atom" if self.pico.shares else "acorn"
            except FAULTS as e:
                self.why = str(e) or type(e).__name__
            finally:
                self.load()
            return not self.pending

    def _save(self, tid):
        with self.plock:
            mine = [dict(c) for c in self.pending if c["id"] == tid]
        for c in [c for c in mine if c["field"] == "fav"]:
            r = self._send(f"fav acorn {'add' if c['value'] else 'remove'} {tid}", 15)
            if not any(l.startswith("OK") for l in r):
                raise RuntimeError(" ".join(r)[:200])
            favs = [f for f in self._favs() if f != tid] + ([tid] if c["value"] else [])
            self._write("favorites.txt", "".join(f + "\n" for f in favs).encode())
        fields = [c for c in mine if c["field"] != "fav"]
        for attempt in range(3):
            if not fields:
                break
            sec, entry = tid.split("/")
            got = next((x for x in self.records() if (x[0], x[2]) == (sec, int(entry))), None)
            if not got:
                self.told.append("A title you changed was removed on another device")
                break
            _, letter, _, rev, rec = got
            use = []
            for c in fields:
                now = self._now(tid, c["field"], rec)
                if (now or None) in ((c["base"] or None), c["value"] or None) or c["field"] == "media" and now == c["base"]:
                    use.append(c)
                else:
                    self.told.append(f"{rec['title']}: {c['field']} was changed on another device too. Theirs is shown now; yours was not saved")
            files, gone = {}, []
            for c in use:
                if c["field"] == "media":
                    files, gone = self._media(rec, c["value"])
                else:
                    self._set(rec, c["field"], c["value"])
            if not use:
                break
            try:
                self.put(rec, letter, rev, files, say=lambda line: None)
                self.delete_media(sec, int(entry), gone)
                break
            except Changed:
                if attempt == 2:
                    raise RuntimeError("this title keeps changing on another device")
                self.sync()
        with self.plock:                                    # not what was changed again meanwhile
            for c in mine:
                for p in [p for p in self.pending if (p["id"], p["field"]) == (tid, c["field"])]:
                    if p["value"] == c["value"]:
                        self.pending.remove(p)
                    else:
                        p["base"] = self._now(tid, c["field"], next((x[4] for x in self.records() if f"{x[0]}/{x[2]}" == tid), {}))
            save(self.pending_path, self.pending)

    def _fetch(self, rel):
        """A picture of the list, now."""
        for root in (self.dir, STAGED if self._staged_stamp("/".join((rel.split("/")[1], rel.split("/")[3]))) else self.dir):
            p = os.path.join(root, *rel.split("/"))
            if os.path.exists(p):
                with open(p, "rb") as f:
                    return f.read()
        ftp = self._ftp()
        try:
            return self._get(ftp, f"{self.remote}/{rel}")
        finally:
            ftp.close()

    def _media(self, rec, value):
        """The title's new picture: sets rec["media"]; (files to send, names to delete afterwards)."""
        old, base = rec.get("media") or {}, librecord.media_dir(rec["section"], rec["entry"])
        files, first = {}, old.get("first")
        if value is None:
            if not first:
                raise RuntimeError("the original picture isn't on the card")
            data, keep = self._fetch(f"{base}/first.webp"), False
        else:
            if old.get("shot") and not first:               # the first change: the original stays beside it
                files["first.webp"] = self._fetch(old["shot"])
            keep = bool(first or old.get("shot"))
            data = b""
            if value:
                with open(os.path.join(self.own, value), "rb") as f:
                    data = f.read()
        media = {}
        if data:
            name = "shot." + kind(data)
            files.update({name: data, **sizes(data)})
            media = {"shot": f"{base}/{name}", "phone_files": ["shot-phone.jpg"], "screen": SCREEN}
        else:
            media = {"none": True}
        if keep:
            media["first"] = True
        media["stamp"] = librecord.stamp(files or {"none": str(time.time()).encode()})
        rec["media"] = media
        before = [os.path.basename(old["shot"])] if old.get("shot") else []
        return files, [n for n in before + ([] if keep or not first else ["first.webp"]) if n not in files]

    def put(self, rec, old_letter=None, rev=0, files=None, say=print):
        if files:                                           # a picture under the same name: not the old one from this copy
            shutil.rmtree(os.path.join(self.dir, *librecord.media_dir(rec["section"], rec["entry"]).split("/")), ignore_errors=True)
        v = super().put(rec, old_letter, rev, files, say)
        self.load()
        return v

    def remove(self, t):
        v = super().remove(t)
        self.load()
        return v

    def keep_picture(self, raw):
        """The user's picture into self.own; its name."""
        name = f"{hashlib.sha1(raw).hexdigest()[:16]}.{kind(raw)}"
        os.makedirs(self.own, exist_ok=True)
        with open(os.path.join(self.own, name), "wb") as f:
            f.write(raw)
        return name

    # ---- in the background
    def poll(self):
        """A page is open."""
        if time.time() - self.checked > SYNC_S:
            self.checked = time.time()
            self.want = True
            self.wake.set()

    def _work(self):
        while True:
            self.wake.wait(RETRY_S if self.pending else None)
            self.wake.clear()
            if not (self.pending or self.want):
                continue
            if not self.pico.job.acquire(blocking=False):   # Play or a switch goes first
                time.sleep(0.5)
                self.wake.set()
                continue
            self.saving = True
            try:
                if self.pending:
                    self.flush()
                elif self.want:
                    self.sync()
                    self.why = ""
            except board.AcornRuns:
                pass
            except FAULTS as e:
                self.why = str(e) or type(e).__name__
            finally:
                self.want = self.saving = False
                self.pico.job.release()

    def state(self):
        told, self.told = self.told, []
        return {"changes": self.changes, "waiting": len(self.pending), "why": self.why, "told": told}
