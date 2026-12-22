"""Add, edit and remove a title, and Revert pictures, from the Amiga page.

After amiga-tango's web/addtitle.py (at cf26a77), without what only its own files needed: here the title list on the
card is the one master. Nothing is written into the amiga-tango folder; its programs (xdftool, hst.imager) are used.
  start(req) / remove(req) / revert(req)   one job at a time, holding the board as Play does; status() is polled
Needs the Amiga: while an Acorn runs a job is refused before anything is touched."""
import base64
import contextlib
import ftplib
import gzip
import hashlib
import io
import json
import os
import posixpath
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import zipfile

from .. import paths
from . import cardlib
from . import ftp_put
from . import librecord
from . import sysdata
from . import titlepics

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = paths.AMIGA_REPO
PICO_DIRS = {"games": "Games", "demos": "Demos", "utils": "Utils"}
ADF_SIZE = 901120
BAD_NAME = re.compile(r'[\\/:*?"<>|;]')
DISK_LABEL_MAX = 12
SEVEN_ZIP = next((p for p in (shutil.which("7z"), shutil.which("7zz"), r"C:\Program Files\7-Zip\7z.exe", r"C:\Program Files (x86)\7-Zip\7z.exe")
                  if p and os.path.exists(p)), None)
XDFTOOL = (os.path.join(ROOT, "toolchain", "amitools-venv", "Scripts", "xdftool.exe") if os.name == "nt"
           else os.path.join(ROOT, "toolchain", "amitools-venv", "bin", "xdftool"))  # a Mac or Linux venv
HST_IMAGER = os.path.join(ROOT, "toolchain", "hst-imager", "hst.imager.exe" if os.name == "nt" else "hst.imager")


def undo_dir(section, entry):
    return os.path.join(sysdata.folder, "picture-undo", section, str(entry))


def folder_of(title):
    c = title[:1].upper()
    return c if "A" <= c <= "Z" else "0"


class Job:
    def __init__(self):
        self.state, self.log, self.screens = "running", [], {}
        self.progress = None  # the step under way: {"what", "done", "total"} in bytes, None between steps
        self.lock = threading.Lock()

    def say(self, line):
        with self.lock:
            self.log.append(line)
            self.progress = None  # a log line ends the step it reports
        print("add-title:", line, flush=True)

    def step(self, what, done, total):
        with self.lock:
            self.progress = {"what": what, "done": done, "total": total}

    def snapshot(self):
        with self.lock:
            return {"state": self.state, "log": list(self.log), "screens": dict(self.screens),
                    "progress": dict(self.progress) if self.progress else None}


class Adder:
    def __init__(self, launcher):
        self.launcher = launcher
        self.job = None

    # ---------------------------------------------------------------- the page's requests
    def _go(self, work, req):
        lock = self.launcher.pico.job
        if not lock.acquire(blocking=False):
            raise ValueError("the board is still busy with the last request")
        job = self.job = Job()

        def run():
            try:
                self.launcher.pico.require_amiga()
                work(job, req)
                job.state = "done"
            except cardlib.Changed:
                job.say("ERROR: the title was changed on another device meanwhile: open it again and redo it")
                job.state = "failed"
                with contextlib.suppress(Exception):
                    self.launcher.card.sync()
                    self.launcher.reload_catalog()
            except Exception as e:
                job.say(f"ERROR: {e}")
                job.state = "failed"
            finally:
                self.launcher.pico.close()
                lock.release()
        threading.Thread(target=run, daemon=True).start()
        return {"ok": True}

    def start(self, req):
        return self._go(self._save, req)

    def remove(self, req):
        return self._go(self._remove, req)

    def revert(self, req):
        return self._go(self._revert, req)

    @staticmethod
    def can_revert(section, entry):
        return entry is not None and os.path.exists(os.path.join(undo_dir(section, entry), "media.json"))

    def status(self):
        return self.job.snapshot() if self.job else {"state": "idle", "log": [], "progress": None}

    # ---------------------------------------------------------------- what all of them need
    def _listed(self, req, must=True):
        """The title as the card has it now; refused when it changed since the page read it."""
        if req.get("section") not in PICO_DIRS:
            raise ValueError("only games, demos and utilities can be changed")
        if self.launcher.card.check(every=0):
            self.launcher.reload_catalog()
        t = self.launcher.titles.get((req["section"], req.get("key")))
        if not t and must:
            raise ValueError("this title is no longer in the list (nothing was changed)")
        if t and req.get("lib_rev") is not None and t["lib_rev"] != req["lib_rev"]:
            raise ValueError(f"{t['title']} was changed since this page was opened: open it again (nothing was changed)")
        return t

    def _own_disks(self, section, t):
        """Its disks that are only its own: in its section's folder, and no other title's."""
        others = {d["path"].lower() for k, o in self.launcher.titles.items() if k != (section, t["key"])
                  for d in o.get("disks", [])}
        return [d["path"] for d in t.get("disks", [])
                if d["path"].startswith(PICO_DIRS[section] + "/") and d["path"].lower() not in others]

    @contextlib.contextmanager
    def _ftp(self):
        f = ftp_put.connect(self.launcher.pico.addr())
        try:
            yield f
        finally:
            f.close()

    def _in_drives(self, paths):
        """Which of these card paths ("Games/P/x.adf") are in a drive now: [(drive, path)] (the Pico's drives)."""
        want = {p.strip("/").lower(): p for p in paths}
        found = []
        for line in self.launcher.pico.command("drives"):
            drive, sep, path = line.partition(": ")
            if sep and drive.strip().isdigit() and path.strip().lower() in want:
                found.append((int(drive), path.strip()))
        self.launcher.pico.close()
        return found

    def _not_in_drives(self, paths):
        """A disk being copied over or deleted must not be in use: the game playing goes on, nothing is changed, and the
        user is told which drive to empty. (The Amiga is not reset for disk changes any more, 2026-12-07: a reset in
        the middle of a game's save could spoil its disk. The Pico's FTP refuses a mounted file as well.)"""
        busy = self._in_drives(paths)
        if busy:
            names = ", ".join(f"{posixpath.basename(p)} is in " + (f"DF{d}" if d < 4 else f"DH{d - 4}") for d, p in busy)
            raise RuntimeError(f"{names}: eject it (or play something else) first; nothing was changed")

    def _not_on_card(self, paths, own):
        """A new disk must not replace one already on the card: refused, nothing changed, unless it is one of [own] (the
        disks of the title being updated). Before 2026-12-10 Add copied over a disk of the same name, which could be
        another title's (as the phones' Add, which refuse it)."""
        own = {p.strip("/").lower() for p in own}
        f = ftp_put.connect(self.launcher.pico.addr())
        try:
            for p in paths:
                if p.strip("/").lower() in own:
                    continue
                try:
                    f.size("/" + p)
                except ftplib.error_perm as e:
                    if str(e).startswith("550"):
                        continue            # not there: free
                    raise
                raise RuntimeError(f"the card already has /{p}: give the title another name, or use the other "
                                   f"title's Edit (nothing was changed)")
        finally:
            f.quit()

    def _off_pico(self, job, paths):
        self._not_in_drives(paths)
        f = ftp_put.connect(self.launcher.pico.addr())
        try:
            for p in paths:
                try:
                    f.delete("/" + p)
                    job.say(f"/{p}: deleted")
                except ftplib.error_perm as e:
                    if str(e).startswith("550") and "not found" in str(e).lower():
                        job.say(f"/{p}: was not there")
                    else:
                        raise RuntimeError(f"/{p}: {e} (is that disk in a drive? eject it first)")
        finally:
            f.quit()

    # ---------------------------------------------------------------- Remove
    def _remove(self, job, req):
        t = self._listed(req)
        own = self._own_disks(t["section"], t)
        job.say(f"removing {t['title']}: {len(own)} disk(s)")
        if own:
            self._not_in_drives(own)
        v = self.launcher.card.remove(t)        # first: a disk without a title does no harm, a title without its disk does
        job.say(f"taken out of the title list on the card (version {v})")
        shutil.rmtree(undo_dir(t["section"], t["entry"]), ignore_errors=True)
        self.launcher.reload_catalog()
        if own:
            self._off_pico(job, own)

    # ---------------------------------------------------------------- Add and Edit
    def _save(self, job, req):
        """What an edit's form leaves out stays: no disks given keeps its disks, no picture given its picture."""
        section, edit = req.get("section"), bool(req.get("edit"))
        title = " ".join(str(req.get("title", "")).split())
        if not 1 <= len(title) <= 60 or BAD_NAME.search(title):
            raise ValueError('a title is 1-60 characters, without \\ / : * ? " < > | ;')
        if not edit:
            req = {**req, "key": f"{folder_of(title)}/{title}", "lib_rev": None}
        t = self._listed(req, must=edit)
        if t and not edit:
            raise ValueError(f"{title} is in the list already: use its Edit (nothing was changed)")
        card = self.launcher.card
        if t:
            old_letter, rev, old = card.record_for(t)
            title = t["title"]
        else:
            old_letter, rev, old = "-", 0, {}
        rec = json.loads(json.dumps(old))
        letter = old.get("folder") or folder_of(title)
        wb = None
        if req.get("workbench"):                # Play boots this Workbench, with the title's disk in DF1
            wb = next((w for (s, _), w in self.launcher.titles.items()
                       if s == "workbench" and w["title"] == req["workbench"] and w.get("disks")), None)
            if not wb:
                raise ValueError(f"no floppy Workbench called {req['workbench']}")
        # everything that can be refused is checked before the card is touched
        pics = self._given_pictures(req)
        mine = [d for d in old.get("disks", []) if d.get("label") != "WB"]
        disks = self._disks(job, req, title) if req.get("disks") else None
        if disks is None and not t:
            raise ValueError("no disks given")
        count = len(disks) if disks else len(mine)
        labels = req.get("disk_names")
        if labels is not None:
            if not isinstance(labels, list) or len(labels) > count:
                raise ValueError(f"disk names: one per disk ({count})")
            labels = [" ".join(str(x or "").split()) for x in labels]
            bad = next((x for x in labels if len(x) > DISK_LABEL_MAX or BAD_NAME.search(x)), None)
            if bad is not None:
                raise ValueError(f'a disk name is up to {DISK_LABEL_MAX} characters, without \\ / : * ? " < > | ; ({bad})')
        found = self._look_up(job, req, title, letter) if section == "games" else {}
        stale = []
        if disks:
            own = self._own_disks(section, t) if t else []
            pico_dir = f"{PICO_DIRS[section]}/{letter}"
            names = [f"{title}.adf"] if count == 1 else [f"{title}_Disk{n}.adf" for n in range(1, count + 1)]
            files = [f"{pico_dir}/{n}" for n in names]
            self._not_in_drives(own + files)
            self._not_on_card(files, own)
            self._copy(job, pico_dir, dict(zip(names, disks)))
            stale = [p for p in own if p not in files]
        else:
            files = [d["path"] for d in mine]
            job.say(f"{title}: keeps its {count} disk(s)")

        def label(n):
            if labels is not None:
                return (labels[n] if n < len(labels) else "") or str(n + 1)
            return mine[n]["label"] if not disks and n < len(mine) else str(n + 1)
        new = [{"label": label(n), "path": p} for n, p in enumerate(files)]
        had_wb = len(mine) != len(old.get("disks", []))
        if wb:
            new.insert(0, {"label": "WB", "path": wb["disks"][0]["path"]})
        if "plan" in rec and [d["path"] for d in new] != [d["path"] for d in old.get("disks", [])]:
            del rec["plan"]
            job.say("its disks changed: its disk plan goes back to the default (Disk 1 in DF0, ...)")
        rec.update(section=section, folder=letter, title=title, disks=new, aga=bool(req.get("aga")))
        rec.setdefault("lang", "en")
        self._put(rec, "profile", req.get("profile"))
        if wb or had_wb:                        # they came with the Workbench
            self._put(rec, "options", wb.get("options") if wb else None)
        if wb and not req.get("profile"):
            rec["profile"] = wb["profile"]
        if disks and not wb:
            machine = rec.get("profile") or ("A1200" if rec["aga"] else "A500")
            if machine in librecord.KS13_PROFILES and librecord.needs_ks2(disks[0][:4]):
                if req.get("profile"):
                    job.say(f"note: disk 1 needs Kickstart 2.0 or later; {machine} will not boot it; kept as chosen")
                else:
                    rec["profile"] = librecord.FFS_PROFILE
                    job.say(f"disk 1 needs Kickstart 2.0 or later: machine {librecord.FFS_PROFILE}")
        for k in ("description", "developer", "publisher", "year"):
            text = str(req.get(k) or "").strip()
            self._put(rec, k, (text if k == "description" else " ".join(text.split())) or found.get(k))
        if found.get("links"):
            rec.setdefault("links", found["links"])
        if found.get("manual"):
            rec["manual"] = found["manual"]
        if not t:
            rec["added"] = True
            rec["entry"] = card.newentry(section)

        media = old.get("media") or {}
        for kind in ("cover", "shot"):          # the user's own picture wins over a looked-up one, and so does the one it has
            if kind not in pics and not media.get(kind) and found.get(kind):
                pics[kind] = found[kind]
        out = {}
        if pics or not t:
            for kind in ("cover", "shot"):
                if kind not in pics and media.get(kind):
                    pics[kind] = self._from_card(media[kind])
            out, rec["media"] = titlepics.make(rec, pics)
            if t:
                self._keep_for_revert(job, section, rec["entry"], old, out)
        v = card.put(rec, old_letter, rev, out, say=job.say)
        job.say(f"{'updated in' if t else 'added to'} the title list on the card (version {v})")
        self.launcher.reload_catalog()
        if stale:                               # last: until here the old record still needed them
            self._off_pico(job, stale)

    @staticmethod
    def _put(rec, key, value):
        if value:
            rec[key] = value
        else:
            rec.pop(key, None)

    @staticmethod
    def _given_pictures(req):
        out = {}
        for kind in ("cover", "shot"):
            if (req.get(kind) or {}).get("data"):
                out[kind] = base64.b64decode(req[kind]["data"])
                titlepics.kind_of(out[kind], "cover" if kind == "cover" else "screenshot")
        return out

    def _from_card(self, rel):
        card = self.launcher.card
        with self._ftp() as f:
            return card._get(f, f"{cardlib.REMOTE}/{rel}")

    def _copy(self, job, pico_dir, disks):
        """The disks onto the card, each read back and compared."""
        host = self.launcher.pico.addr()
        with self._ftp() as f:
            cardlib.CardLib._mkdirs(f, "/" + pico_dir)
        work = tempfile.mkdtemp(prefix="addtitle-")
        try:
            for name, data in disks.items():
                local, remote = os.path.join(work, "disk.adf"), f"/{pico_dir}/{name}"
                with open(local, "wb") as f:
                    f.write(data)
                try:
                    ftp_put.put(host, local, remote, 10, lambda d, n: job.step(f"Copying {name} to the card", d, n))
                    back = ftp_put.remote_sha256(host, remote, len(data), 10, lambda d, n: job.step(f"Checking {name} on the card", d, n))
                except SystemExit as e:         # ftp_put gives up with sys.exit
                    raise RuntimeError(f"{name}: {e}")
                if back != hashlib.sha256(data).hexdigest():
                    raise RuntimeError(f"{name}: read back differs")
                job.say(f"{remote}: copied and read back identical")
        finally:
            shutil.rmtree(work, ignore_errors=True)

    def _look_up(self, job, req, title, letter):
        """Text, pictures and the manual from OpenRetro and the Internet Archive ({}: nothing found or not asked for)."""
        if not (req.get("lookup_media") or req.get("lookup_manual")):
            return {}
        work, key = tempfile.mkdtemp(prefix="addtitle-"), f"{letter}/{title}"
        try:
            games = os.path.join(work, "games.json")
            with open(games, "w", encoding="utf-8") as f:
                json.dump({"games": [{"title": title, "folder": letter, "lang": "en"}]}, f)
            job.say("looking it up on OpenRetro...")
            r = subprocess.run([sys.executable, "-X", "utf8", os.path.join(HERE, "fetch_media.py"), games, work, "--titles", title, "--refresh"],
                               capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300)
            for line in [x for x in (r.stdout + r.stderr).splitlines() if x.startswith("  ")][-3:]:
                job.say(line)
            db = os.path.join(work, "media.json")
            hit = {}
            if os.path.exists(db):
                with open(db, encoding="utf-8") as f:
                    hit = json.load(f).get(key, {})
            out = {}
            if req.get("lookup_media"):
                out = {k: hit[k] for k in ("description", "developer", "publisher", "year", "links") if hit.get(k)}
                for kind in ("cover", "shot"):
                    if hit.get(kind):
                        with open(os.path.join(work, *hit[kind].split("/")), "rb") as f:
                            out[kind] = f.read()
            if req.get("lookup_manual") and hit.get("manuals"):
                job.say(f"fetching the manual: {hit['manuals'][0]['label']}")
                from . import manual
                out["manual"] = manual.fetch(hit["manuals"][0], key)
                self.launcher.card.forget_manuals()
            return out
        except Exception as e:
            job.say(f"  (the lookup failed: {e}; carrying on without it)")
            return {}
        finally:
            shutil.rmtree(work, ignore_errors=True)

    # ---------------------------------------------------------------- Revert pictures
    def _keep_for_revert(self, job, section, entry, old, files):
        """Before a title's pictures are first replaced: the card's files, kept on this PC. A second change keeps the first's."""
        undo = undo_dir(section, entry)
        if os.path.exists(os.path.join(undo, "media.json")):
            return
        shutil.rmtree(undo, ignore_errors=True)
        os.makedirs(os.path.join(undo, "files"))
        absent = []
        with self._ftp() as f:
            for name in files:
                try:
                    data = self.launcher.card._get(f, f"{cardlib.REMOTE}/{librecord.media_dir(section, entry)}/{name}")
                except ftplib.error_perm:
                    absent.append(name)
                    continue
                with open(os.path.join(undo, "files", name), "wb") as out:
                    out.write(data)
        with open(os.path.join(undo, "media.json"), "w", encoding="utf-8") as out:      # last: it marks the copy complete
            json.dump({"media": old.get("media"), "absent": absent}, out)
        job.say("the old pictures are kept on this PC: Revert pictures puts them back")

    def _revert(self, job, req):
        t = self._listed(req)
        section, entry, card = t["section"], t["entry"], self.launcher.card
        if not self.can_revert(section, entry):
            raise ValueError("nothing to revert for this title")
        undo = undo_dir(section, entry)
        with open(os.path.join(undo, "media.json"), encoding="utf-8") as f:
            kept = json.load(f)
        files = {}
        for n in sorted(os.listdir(os.path.join(undo, "files"))):
            with open(os.path.join(undo, "files", n), "rb") as f:
                files[n] = f.read()
        letter, rev, rec = card.record_for(t)
        if kept["media"]:                       # a new stamp: every copy must fetch them again
            rec["media"] = {**kept["media"], "stamp": librecord.stamp({**files, "revert": b"1"})}
        else:
            rec.pop("media", None)
        v = card.put(rec, letter, rev, files, say=job.say)
        card.delete_media(section, entry, kept["absent"])
        shutil.rmtree(undo, ignore_errors=True)
        self.launcher.reload_catalog()
        job.say(f"the old pictures are back in the title list on the card (version {v})")

    # ---------------------------------------------------------------- the disks from the page's files (as in amiga-tango)
    def _disks(self, job, req, title):
        """The disks from the page's files (base64), in name order: .adf, .adz (a gzipped ADF), or .zip / .lha / .lzh
        archives holding ADFs or ADZs. An archive with no disk image in it (a program, as on Aminet) becomes one
        880K OFS disk with its files on it (req "make_disk"), named after the title, optionally starting the program
        by itself (req "bootable")."""
        out, software = [], []
        work = tempfile.mkdtemp(prefix="addtitle-")  # archives from the internet: unpacked here, only read, never run
        try:
            for n, f in enumerate(sorted(req.get("disks") or [], key=lambda f: f.get("name", "").lower())):
                name, data = f.get("name", ""), base64.b64decode(f.get("data", ""))
                if name.lower().endswith((".zip", ".lha", ".lzh")):
                    tree = self._unpack(name, data, os.path.join(work, str(n)))
                    found = sorted((os.path.join(dp, fn) for dp, _, fs in os.walk(tree) for fn in fs
                                    if fn.lower().endswith((".adf", ".adz"))), key=lambda p: os.path.basename(p).lower())
                    if found:
                        for pth in found:
                            with open(pth, "rb") as fh:
                                out.append(unadz(pth, fh.read()))
                    else:
                        software.append((name, tree))
                else:
                    out.append(unadz(name, data))
            if software:
                if not req.get("make_disk"):
                    raise ValueError(f"{software[0][0]}: no .adf inside (tick 'make a disk from its files' for a program)")
                if len(software) > 1 or out:
                    raise ValueError("a program's archive makes one disk: give it on its own")
                out.append(self._make_disk(job, software[0][0], software[0][1], title, bool(req.get("bootable")), work))
        finally:
            shutil.rmtree(work, ignore_errors=True)
        if not out:
            raise ValueError("no ADF given")
        if len(out) > 8:
            raise ValueError("at most 8 disks")
        for n, d in enumerate(out, 1):
            if len(d) != ADF_SIZE:
                raise ValueError(f"disk {n} is {len(d)} bytes, not an 880K ADF ({ADF_SIZE})")
        return out

    def _unpack(self, name, data, dest):
        """A .zip (Python) or .lha/.lzh (7-Zip) into dest; returns dest."""
        os.makedirs(dest, exist_ok=True)
        if name.lower().endswith(".zip"):
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                z.extractall(dest)  # extractall keeps every file inside dest
            return dest
        if not SEVEN_ZIP:
            raise ValueError("an .lha needs 7-Zip (https://www.7-zip.org): install it, or unpack it first")
        src = dest + os.path.splitext(name)[1].lower()
        with open(src, "wb") as f:
            f.write(data)
        r = subprocess.run([SEVEN_ZIP, "x", "-y", "-bd", f"-o{dest}", src], capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=120)
        if r.returncode:
            # 7-Zip cannot decode the old -lh1- method (LHarc 1.x, still on Aminet, e.g. sysdiag-0.1.4.lha); hst-imager
            # can (tools/refresh_whdload_installs.py uses it for the same reason)
            if os.path.exists(HST_IMAGER):
                shutil.rmtree(dest, ignore_errors=True)            # whatever 7-Zip wrote before it stopped
                h = subprocess.run([HST_IMAGER, "fs", "extract", src, dest, "-r", "-md", "-f", "-q", "-uae", "None"],
                                   capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=120)
                if h.returncode == 0:
                    return dest
                raise ValueError(f"{name}: neither 7-Zip nor hst-imager could unpack it "
                                 f"({(h.stdout + h.stderr).strip()[-200:]})")
            raise ValueError(f"{name}: 7-Zip could not unpack it ({(r.stdout + r.stderr).strip()[-200:]})")
        return dest

    def _make_disk(self, job, name, tree, title, bootable, work):
        """An 880K OFS disk named after the title with the archive's files on it (amitools' xdftool)."""
        if not os.path.exists(XDFTOOL):
            raise ValueError("making a disk needs amitools: python -m venv toolchain/amitools-venv, then "
                             "toolchain/amitools-venv/Scripts/python (bin/python on a Mac) -m pip install amitools")
        renamed = fit_names(tree)
        for old, new in renamed:
            job.say(f"  name too long for an Amiga floppy (30 characters): {old} -> {new}")
        for path, n in fix_guide_links(tree, renamed):
            job.say(f"  {path}: {n} link(s) to a renamed file updated")
        items = sorted(os.listdir(tree), key=str.lower)  # most Aminet archives: one folder and its .info
        adf = os.path.join(work, "made.adf")
        volume = title[:30]
        cmd = [XDFTOOL, adf, "create", "size=880Ki", "+", "format", volume, "ofs"]
        for it in items:
            cmd += ["+", "write", os.path.join(tree, it)]
        start = None
        if bootable:
            start = find_program(tree)
            if not start:
                raise ValueError(f"{name}: no Amiga program found to start (untick 'start it by itself')")
            sdir = os.path.join(work, "boot", "s")
            os.makedirs(sdir, exist_ok=True)
            with open(os.path.join(sdir, "startup-sequence"), "w", encoding="latin-1", newline="\n") as f:
                f.write(f'"{start}"\n')
            if "s" in (i.lower() for i in items):
                raise ValueError(f"{name}: has its own s/ folder; untick 'start it by itself'")
            cmd += ["+", "write", sdir, "+", "boot", "install"]
        r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=120)
        if r.returncode or not os.path.exists(adf):
            msg = (r.stdout + r.stderr).strip()
            raise ValueError(f"{name}: the files do not fit on one 880K disk" if any(w in msg.lower() for w in ("no free blocks", "space", "full"))
                             else f"{name}: could not make the disk ({msg[-200:]})")
        info = subprocess.run([XDFTOOL, adf, "info"], capture_output=True, text=True, encoding="utf-8", errors="replace")
        used = next((l.split()[-1] for l in info.stdout.splitlines() if l.startswith("used:")), "?")
        job.say(f"{name}: made a disk '{volume}' from its files ({len(items)} item(s), {used} used)" +
                (f", starting {start}" if start else ""))
        with open(adf, "rb") as f:
            return f.read()


AMIGA_NAME_MAX = 30  # OFS and FFS (before OS 3.2's long names): a longer name is refused


def fit_names(tree):
    """Shorten names that do not fit an Amiga floppy, in place. A file and its icon (X and X.info) stay a pair: the
    main part of the name is shortened so that X.info fits too, and the extension (.guide, .mod) is kept. Returns the
    renames as (old path, new name) for the log."""
    done = []
    for dp, dirs, files in os.walk(tree, topdown=False):  # bottom-up: a folder's contents before the folder itself
        names = set(dirs) | set(files)
        taken = {n.lower() for n in names}

        def shorter(n, limit):
            stem, dot, ext = n.rpartition(".")
            if not dot or len(ext) > 6 or not stem:
                stem, ext = n, ""
            ext = "." + ext if ext else ""
            base = stem[:limit - len(ext)]
            cand, k = base + ext, 1
            while cand.lower() in taken:
                k += 1
                cand = base[:limit - len(ext) - len(str(k)) - 1] + "~" + str(k) + ext
            taken.add(cand.lower())
            return cand

        def move(old, new):
            os.rename(os.path.join(dp, old), os.path.join(dp, new))
            done.append((os.path.relpath(os.path.join(dp, old), tree).replace(os.sep, "/"), new))

        for n in sorted(names, key=str.lower):
            if n.lower().endswith(".info"):
                continue
            icon = next((m for m in names if m.lower() == (n + ".info").lower()), None)
            limit = AMIGA_NAME_MAX - 5 if icon else AMIGA_NAME_MAX
            if len(n) > limit:
                new = shorter(n, limit)
                move(n, new)
                if icon:
                    move(icon, new + ".info")
                    names.discard(icon)
        for n in sorted(names, key=str.lower):  # icons on their own (a drawer's or the disk's): shorten as a whole
            if n.lower().endswith(".info") and len(n) > AMIGA_NAME_MAX and os.path.exists(os.path.join(dp, n)):
                move(n, shorter(n[:-5], AMIGA_NAME_MAX - 5) + ".info")
    return done


def fix_guide_links(tree, renamed):
    """After fit_names: AmigaGuide documents (.guide) that name a renamed file (LINK "Old.guide/main", a picture, a
    module) get the new name, so their links still work. The old name is replaced only where it stands as a whole
    name (not inside a longer one). Returns (path, replacements) per changed document."""
    pairs = [(os.path.basename(old), new) for old, new in renamed if not old.lower().endswith(".info")]
    if not pairs:
        return []
    changed = []
    for dp, _, files in os.walk(tree):
        for fn in files:
            if not fn.lower().endswith(".guide"):
                continue
            p = os.path.join(dp, fn)
            with open(p, "rb") as f:
                text = f.read().decode("latin-1")  # Amiga text is ISO 8859-1: every byte maps, nothing is lost
            total = 0
            for old, new in pairs:
                text, n = re.subn(r'(?<![\w.~-])' + re.escape(old) + r'(?![\w~-])', new, text, flags=re.IGNORECASE)
                total += n
            if total:
                with open(p, "wb") as f:
                    f.write(text.encode("latin-1"))
                changed.append((os.path.relpath(p, tree).replace(os.sep, "/"), total))
    return changed


def find_program(tree):
    """The first Amiga program (a hunk file: 000003F3) in an unpacked archive, shallowest first, as an AmigaDOS path
    from the disk's root ("ProTracker/ProTracker"); libraries, devices and the like are skipped."""
    found = []
    for dp, dirs, files in os.walk(tree):
        rel = os.path.relpath(dp, tree)
        parts = [] if rel == "." else rel.split(os.sep)
        if any(p.lower() in ("libs", "devs", "c", "l", "s", "fonts", "locale", "catalogs") for p in parts):
            continue
        for fn in sorted(files, key=str.lower):
            if fn.lower().endswith((".info", ".library", ".device", ".datatype", ".txt", ".doc", ".guide", ".readme")):
                continue
            try:
                with open(os.path.join(dp, fn), "rb") as f:
                    if f.read(4) == b"\x00\x00\x03\xf3":
                        found.append((len(parts), "/".join(parts + [fn])))
            except OSError:
                pass
    return min(found)[1] if found else None


def unadz(name, data):
    """An .adz is a gzipped ADF."""
    return gzip.decompress(data) if name.lower().endswith(".adz") else data
