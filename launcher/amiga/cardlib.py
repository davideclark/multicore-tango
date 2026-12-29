"""The web launcher's copy of the master title list on the Tang's card (docs/master-title-list-design-2026-12-07.md).

The list is the Pico's (src/FPGA-Companion/src/lib.c): this reads it by FTP into web/cache/<host>/ and changes it only
through the Pico's "lib" commands. build() gives the same structure as web/library.py's build(), so the pages work
from either.

  sync()            version.txt by FTP; the letter files whose version changed, and system.json once
  build()           {"sections": [...], "kickstarts": {...}} from the copy
  newentry(sec)     the next free number
  put(t, files)     a title's record (and its pictures) to the card: incoming/ + "lib put" at the rev it was read at
  remove(t)         "lib remove" at the rev it was read at (the Pico deletes its pictures, pad mapping, favourite)
  media(rel)        a picture: the copy here, else the staged list (sd-staging/library/<host>), else FTP from the card
  backup()          the copy into web/backup/<host>/, and to the NAS when it can be reached
Reading uses FTP, not the shell: the Pico's console messages can land in the middle of a shell reply.
"""
import ftplib
import io
import json
import os
import re
import shutil
import socket
import threading
import time
import uuid

from .. import paths  # noqa: E402

HERE = paths.AMIGA_DATA
ROOT = paths.AMIGA_REPO
from . import ftp_put    # noqa: E402
from . import librecord  # noqa: E402
from . import pictures   # noqa: E402

REMOTE = "/Launcher/library"
SECTIONS = [("workbench", "Workbench"), ("games", "Games"), ("demos", "Demos"), ("utils", "Utilities")]
NAS = r"\\DS1621plus\Development\multicore-tango\backup"
KEY_RE = re.compile(r"^(games|demos|utils|workbench)/([0-9A-Z_])$")
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


def fill_demo_whd(by):
    """The WHDLoad details of the demos on demos.hdf (demo_whd.json, tools/make_demo_whd.py) for a list without them, on a
    system with that disk. Only in what the pages show: never written to the card."""
    if not any(h.lower().endswith("/demos.hdf") for t in by["workbench"]
               for h in ([t["hdd"]] if isinstance(t.get("hdd"), str) else t.get("hdd") or [])):
        return
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "demo_whd.json"), encoding="utf-8") as f:
        known = json.load(f)
    for t in by["demos"]:
        if not t.get("whd") and t["key"] in known:
            t["whd"] = known[t["key"]]


class Changed(Exception):
    """The title changed (or went) on another device since it was read: reload and try again."""


class CardLib:
    remote, key_re = REMOTE, KEY_RE
    command = "lib"                         # the Pico's commands for this list (acorn/cardlist.py has another)
    extra = ()                              # more files of the list that a backup has

    def __init__(self, pico, host):
        self.pico = pico
        self.host = host
        self.dir = os.path.join(HERE, "cache", host)
        self.seed = os.path.join(ROOT, "sd-staging", "library", host, "Launcher", "library")
        self.old = os.path.join(paths.AMIGA_WEB, "cache", host)     # amiga-tango's launcher's copy: read, never changed
        self._first_copy()
        self.lock = threading.RLock()
        self.version = None
        self.checked = 0
        self.built = None                  # the version build() last made the pages from
        self._manuals = None
        self._ip = None
        self.backup_dir, self.nas_dir = os.path.join(HERE, "backup", host), os.path.join(NAS, host)
        self._backup_lock = threading.Lock()
        self.pictures = pictures.Pictures(self._ftp, lambda ftp, rel: pictures.read(ftp, f"{self.remote}/{rel}"), self._write, pico.job.locked)

    def _first_copy(self):
        """The first start: the list (not the pictures) as amiga-tango's launcher last read it, so there is one to show
        while an Acorn runs. sync() brings it up to date."""
        if self.available() or not os.path.exists(os.path.join(self.old, "version.txt")):
            return
        with open(os.path.join(self.old, "version.txt"), encoding="utf-8") as f:
            _, keys = self._parse_versions(f.read())
        for rel in [k + ".txt" for k in keys] + ["system.json", "version.txt"]:     # version.txt last, as sync()
            src = os.path.join(self.old, *rel.split("/"))
            if os.path.exists(src):
                with open(src, "rb") as f:
                    self._write(rel, f.read())

    def _ftp(self):
        """An FTP session; the Pico's address is looked up once (an mDNS name takes seconds each time)."""
        for attempt in (0, 1):
            if not self._ip or attempt:
                self._ip = self.pico.addr(fresh=bool(attempt)) if hasattr(self.pico, "addr") else socket.gethostbyname(self.pico.host)
            try:
                return ftp_put.connect(self._ip)
            except OSError:
                if attempt:
                    raise

    # ------------------------------------------------------------------ reading
    def available(self):
        return os.path.exists(os.path.join(self.dir, "version.txt"))

    @classmethod
    def _parse_versions(cls, text):
        lines = text.splitlines()
        top = int(lines[0]) if lines and lines[0].strip().isdigit() else 0
        keys = {}
        for l in lines[1:]:
            parts = l.split()
            if len(parts) == 2 and cls.key_re.match(parts[0]) and parts[1].isdigit():
                keys[parts[0]] = int(parts[1])
        return top, keys

    @staticmethod
    def _system_version(text):
        """version.txt's "system <v>" line (system.json changed through 'lib system'; 2026-12-08), 0 if none."""
        for l in text.splitlines()[1:]:
            parts = l.split()
            if len(parts) == 2 and parts[0] == "system" and parts[1].isdigit():
                return int(parts[1])
        return 0

    def _local_text(self):
        p = os.path.join(self.dir, "version.txt")
        return open(p, encoding="utf-8").read() if os.path.exists(p) else ""

    def _local_versions(self):
        p = os.path.join(self.dir, "version.txt")
        if not os.path.exists(p):
            return 0, {}
        return self._parse_versions(open(p, encoding="utf-8").read())

    def _get(self, ftp, remote):
        buf = io.BytesIO()
        ftp.retrbinary(f"RETR {remote}", buf.write)
        return buf.getvalue()

    def sync(self):
        """Brings the copy up to the card's list. True if anything changed. Raises if the card has no list."""
        with self.lock:
            ftp = self._ftp()
            try:
                try:
                    vtext = self._get(ftp, f"{self.remote}/version.txt").decode("utf-8")
                except ftplib.error_perm:
                    raise RuntimeError(f"the Tang's card has no title list ({self.remote[1:]})")
                top, keys = self._parse_versions(vtext)
                ltop, lkeys = self._local_versions()
                self.checked = time.time()
                if top == ltop and self.available():
                    self.version = top
                    return False
                os.makedirs(self.dir, exist_ok=True)
                if (not os.path.exists(os.path.join(self.dir, "system.json")) or top < ltop
                        or self._system_version(vtext) != self._system_version(self._local_text())):
                    data = self._get(ftp, f"{self.remote}/system.json")
                    self._write("system.json", data)
                before, after = {}, {}                          # entry -> its "media", per section
                for key, v in keys.items():
                    if lkeys.get(key) != v or not os.path.exists(self._letter_path(key)) or top < ltop:
                        if os.path.exists(self._letter_path(key)):
                            before.update(self._media_of(key, open(self._letter_path(key), "rb").read()))
                        seed = os.path.join(self.seed, *key.split("/")) + ".txt"
                        if v == 1 and os.path.exists(seed):   # as made (make_library.py): the staged copy is the same
                            self._write(key + ".txt", open(seed, "rb").read())
                        else:
                            self._write(key + ".txt", self._get(ftp, f"{self.remote}/{key}.txt"))
                        after.update(self._media_of(key, open(self._letter_path(key), "rb").read()))
                self._pictures_changed(ftp, before, after)
                for key in lkeys:
                    if key not in keys and os.path.exists(self._letter_path(key)):
                        os.remove(self._letter_path(key))
                self._write("version.txt", vtext.encode("utf-8"))   # last: a cut-off sync is done again
                self.version = top
                self.pictures.forget_missing()
                return True
            finally:
                try:
                    ftp.quit()
                except Exception:
                    pass

    def check(self, every=15):
        """sync() at most every `every` seconds (the page polls); True if the pages need building again (the copy is
        not the version they were built from, whoever brought it up to date). Errors: False."""
        if time.time() - self.checked >= every:
            try:
                self.sync()
            except Exception:
                self.checked = time.time()
        return self.built is not None and self._local_versions()[0] != self.built

    @staticmethod
    def _media_of(key, data):
        """{(section, entry): its record's "media" as text} of a letter file."""
        sec, out = key.split("/")[0], {}
        for line in data.decode("utf-8").splitlines():
            parts = line.split("\t", 2)
            if len(parts) == 3:
                try:
                    out[(sec, int(parts[0]))] = json.dumps(json.loads(parts[2]).get("media"), sort_keys=True)
                except ValueError:
                    pass
        return out

    def _pictures_changed(self, ftp, before, after):
        """A title whose pictures were replaced (its "media" changed, its file names may not have): this copy's files
        of it go, and its full-size pictures (the ones the pages show) are fetched again at once, so the first build's
        staged copy (seed) never stands in for them."""
        for (sec, entry), m in after.items():
            if (sec, entry) not in before or before[(sec, entry)] == m:
                continue
            d = os.path.join(self.dir, *librecord.media_dir(sec, entry).split("/"))
            shutil.rmtree(d, ignore_errors=True)
            media = json.loads(m) or {}
            for kind in ("cover", "shot"):
                if media.get(kind):
                    try:
                        self._write(media[kind], self._get(ftp, f"{self.remote}/{media[kind]}"))
                    except Exception:
                        pass                                    # fetched when a page asks (media())

    def _letter_path(self, key):
        return os.path.join(self.dir, *key.split("/")) + ".txt"

    def _write(self, rel, data):
        p = os.path.join(self.dir, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p + ".tmp", "wb") as f:
            f.write(data)
        os.replace(p + ".tmp", p)

    def records(self):
        """(section, letter, entry, rev, record) for every title in the copy."""
        _, keys = self._local_versions()
        out = []
        for key in keys:
            sec, letter = key.split("/")
            p = self._letter_path(key)
            if not os.path.exists(p):
                continue
            for line in open(p, encoding="utf-8"):
                parts = line.rstrip("\n").split("\t", 2)
                if len(parts) == 3 and parts[0].isdigit() and parts[1].isdigit():
                    out.append((sec, letter, int(parts[0]), int(parts[1]), json.loads(parts[2])))
        return out

    def manuals(self):
        if self._manuals is None:
            self._manuals = {}
            for d in (paths.AMIGA_WEB, paths.AMIGA_DATA):       # ours win
                p = os.path.join(d, "media", "manuals", "index.json")
                if os.path.exists(p):
                    with open(p, encoding="utf-8") as f:
                        self._manuals.update(json.load(f))
        return self._manuals

    def forget_manuals(self):
        self._manuals = None

    def to_title(self, sec, letter, entry, rev, rec):
        """A record as the pages and server.py know a title (library.py's shape)."""
        t = {k: v for k, v in rec.items() if k != "media"}
        t.update(section=sec, entry=entry, lib_letter=letter, lib_rev=rev)
        t.setdefault("key", f"{t.get('folder', '')}/{t['title']}")
        m = rec.get("media") or {}
        for kind in ("cover", "shot"):
            if m.get(kind):
                t[kind] = "lib/" + m[kind] + (f"?s={m['stamp']}" if m.get("stamp") else "")  # a browser fetches a new one
        man = rec.get("manual")
        if man:
            local = self.manuals().get(t["key"]) if sec == "games" else None
            t["manual"] = {"label": man.get("label") or "Manual", "pages": man.get("pages"), "url": man.get("url")}
            if local:  # its pages rendered on this PC (tools/fetch_manuals.py): shown as before
                t["manual"].update(dir="media/manuals/" + local["dir"], pages=local["pages"])
        w = rec.get("whd")
        if w and isinstance(w.get("update"), dict):
            t["whd"] = {**w, "update": [{**s, "ok": True, "why": ""} for s in w["update"].get("slaves", [])],
                        "update_adf": w["update"].get("adf")}
        return t

    def build(self):
        self.built = self._local_versions()[0]
        sysj = {}
        p = os.path.join(self.dir, "system.json")
        if os.path.exists(p):
            sysj = json.load(open(p, encoding="utf-8"))
        by = {sid: [] for sid, _ in SECTIONS}
        for sec, letter, entry, rev, rec in self.records():
            if sec in by:
                by[sec].append(self.to_title(sec, letter, entry, rev, rec))
        fill_demo_whd(by)
        for sid in by:
            by[sid].sort(key=lambda t: (t.get("folder") or "", t["title"].lower()))
        return {"sections": [{"id": sid, "name": name, "titles": by[sid]} for sid, name in SECTIONS],
                "kickstarts": sysj.get("kickstarts", {}), "system": sysj}

    # ------------------------------------------------------------------ changing
    def _shell(self, cmd, timeout=30):
        """A lib command; its OK/ERROR line (the console's own messages around it are ignored)."""
        reply = self._send(self.command + cmd[3:], timeout)
        for line in reversed(reply):
            line = ANSI.sub("", line).strip()
            if line.startswith("OK") or line.startswith("ERROR"):
                return line
        raise RuntimeError(f"no answer to '{cmd}': {' '.join(reply)[:200]}")

    def _send(self, line, timeout):
        return self.pico.command(line, timeout=timeout)

    def newentry(self, section):
        r = self._shell(f"lib newentry {section}")
        if not r.startswith("OK "):
            raise RuntimeError(f"lib newentry: {r}")
        return int(r.split()[1])

    def put(self, rec, old_letter=None, rev=0, files=None, say=print):
        """rec: the full record (with "entry", "section", "folder", "title"); old_letter/rev: where and at what rev it
        was read ("-"/0: a new title); files: {name: bytes} for its media folder (uploaded first). Returns the new
        version. Raises Changed when another device changed it in between."""
        sec, entry = rec["section"], rec["entry"]
        with self.lock:
            ftp = self._ftp()
            try:
                if files:
                    d = f"{self.remote}/{librecord.media_dir(sec, entry)}"
                    self._mkdirs(ftp, d)
                    for name, data in files.items():
                        ftp.storbinary(f"STOR {d}/{name}", io.BytesIO(data))
                        if ftp_put.remote_size(ftp, f"{d}/{name}") != len(data):
                            raise RuntimeError(f"{name} did not arrive whole on the card")
                    say(f"{len(files)} picture file(s) on the card ({sum(len(v) for v in files.values()) // 1024} KB)")
                name = uuid.uuid4().hex[:12] + ".json"
                body = librecord.compact(rec).encode("utf-8")
                self._mkdirs(ftp, f"{self.remote}/incoming")
                ftp.storbinary(f"STOR {self.remote}/incoming/{name}", io.BytesIO(body))
            finally:
                ftp.quit()
            r = self._shell(f"lib put {sec}/{entry} {old_letter or '-'} {rev} {name}")
            if r.startswith("ERROR: CHANGED") or r.startswith("ERROR: EXISTS"):
                self.checked = 0
                raise Changed(r[7:])
            if not r.startswith("OK "):
                raise RuntimeError(f"lib put: {r}")
            v = int(r.split()[1])
            line = f"{entry}\t{v}\t" + librecord.compact(rec)
            new_letter = librecord.letter(rec)
            changes = {f"{sec}/{new_letter}": (entry, line)}
            if old_letter and old_letter != "-" and old_letter != new_letter:
                changes[f"{sec}/{old_letter}"] = (entry, None)          # moved: gone from its old letter file
            if files:                                   # this copy's pictures of it: the new ones (same names)
                for name, data in files.items():
                    self._write(f"{librecord.media_dir(sec, entry)}/{name}", data)
            if not self._apply_own(changes, v):
                self.sync()
            self._backup_soon()
            return v

    def delete_media(self, sec, entry, names):
        """Picture files of a title off the card and this copy (a revert: the ones a change had added)."""
        if not names:
            return
        d = librecord.media_dir(sec, entry)
        with self.lock:
            ftp = self._ftp()
            try:
                for name in names:
                    try:
                        ftp.delete(f"{self.remote}/{d}/{name}")
                    except ftplib.error_perm:
                        pass
            finally:
                ftp.quit()
        for name in names:
            p = os.path.join(self.dir, *d.split("/"), name)
            if os.path.exists(p):
                os.remove(p)

    def remove(self, t):
        with self.lock:
            r = self._shell(f"lib remove {t['section']}/{t['entry']} {t['lib_letter']} {t['lib_rev']}")
            if r.startswith("ERROR: CHANGED"):
                self.checked = 0
                raise Changed(r[7:])
            if not r.startswith("OK "):
                raise RuntimeError(f"lib remove: {r}")
            v = int(r.split()[1])
            if not self._apply_own({f"{t['section']}/{t['lib_letter']}": (t["entry"], None)}, v):
                self.sync()
            self._backup_soon()
            return v

    def system(self):
        """system.json as this copy has it: the machines, Kickstarts and WHDLoad set-up ({} if there is none)."""
        p = os.path.join(self.dir, "system.json")
        return json.load(open(p, encoding="utf-8")) if os.path.exists(p) else {}

    def put_system(self, sysj, say=print):
        """Replaces system.json on the card through the Pico ('lib system'), at the version this copy read it at.
        Raises Changed when another device changed it in between. Returns the new version."""
        with self.lock:
            rev = self._system_version(self._local_text())
            name = uuid.uuid4().hex[:12] + ".json"
            body = (json.dumps(sysj, ensure_ascii=False, indent=1) + "\n").encode("utf-8")
            ftp = self._ftp()
            try:
                self._mkdirs(ftp, f"{self.remote}/incoming")
                ftp.storbinary(f"STOR {self.remote}/incoming/{name}", io.BytesIO(body))
            finally:
                ftp.quit()
            r = self._shell(f"lib system {name} {rev}")
            if r.startswith("ERROR: CHANGED"):
                self.checked = 0
                raise Changed(r[7:])
            if not r.startswith("OK "):
                raise RuntimeError(f"lib system: {r}")
            self.sync()
            self._backup_soon()
            say(f"system.json changed on the card (version {r.split()[1]})")
            return int(r.split()[1])

    def _apply_own(self, changes, v):
        """This launcher's own change, put into its copy without reading anything back: the Pico answered version v and
        the copy is at v - 1 (nothing else changed in between), so the new lines are known exactly. changes: {letter
        file key: (entry, its new line, or None when it left that file)}. False (the caller syncs) otherwise."""
        top, keys = self._local_versions()
        if top != v - 1 or not all(k in keys or line for k, (_, line) in changes.items()):
            return False
        for key, (entry, line) in changes.items():
            p = self._letter_path(key)
            old = open(p, encoding="utf-8").read().splitlines() if os.path.exists(p) else []
            out, done = [], False
            for l in old:
                if l.split("\t", 1)[0] == str(entry):
                    if line and not done:
                        out.append(line)
                    done = True
                else:
                    out.append(l)
            if line and not done:
                out.append(line)                                # new in this letter file: at its end, as the Pico
            self._write(key + ".txt", ("".join(x + "\n" for x in out)).encode("utf-8"))
            keys[key] = v
        sv = self._system_version(self._local_text())
        text = f"{v}\n" + "".join(f"{k} {n}\n" for k, n in keys.items()) + (f"system {sv}\n" if sv else "")
        self._write("version.txt", text.encode("utf-8"))      # last: as sync()
        self.version = v
        return True

    def _backup_soon(self):
        """A backup after a change, in the background; one at a time (two at once fought over the same files)."""
        def run():
            with self._backup_lock:
                self.backup(say=lambda line: None)
        threading.Thread(target=run, daemon=True).start()

    @staticmethod
    def _mkdirs(ftp, path):
        parts = path.strip("/").split("/")
        for i in range(1, len(parts) + 1):
            try:
                ftp.mkd("/" + "/".join(parts[:i]))
            except ftplib.error_perm:
                pass

    def record_for(self, t):
        """The title's record as it is in the copy (to edit and put back)."""
        for sec, letter, entry, rev, rec in self.records():
            if sec == t["section"] and entry == t["entry"]:
                return letter, rev, rec
        raise Changed("not in the list any more")

    # ------------------------------------------------------------------ pictures
    def media(self, rel):
        """The local path of a picture from the list (rel: "media/..."), fetched from the card when needed (pictures.py);
        None if there is none. Raises pictures.Pending while it is on its way."""
        if ".." in rel.split("/") or not rel.startswith("media/"):
            return None
        p = os.path.join(self.dir, *rel.split("/"))
        if os.path.exists(p):
            return p
        for there in (self.old, self.seed):
            s = os.path.join(there, *rel.split("/"))
            if os.path.exists(s):
                return s
        return p if self.pictures.get(rel) else None

    # ------------------------------------------------------------------ backup
    def backup(self, say=print):
        """The list (not the pictures) into web/backup/<host>/, and to the NAS when it is there (it may not be,
        away from home: then only the local copy)."""
        files = ["version.txt", "system.json", *self.extra] + [k + ".txt" for k in self._local_versions()[1]]
        local = self.backup_dir
        for rel in files:
            src = os.path.join(self.dir, *rel.split("/"))
            if os.path.exists(src):
                dst = os.path.join(local, *rel.split("/"))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(src, dst)
        result = {"local": local, "nas": None}

        def to_nas():
            try:
                if os.path.isdir(os.path.dirname(NAS)):
                    dst = self.nas_dir
                    shutil.copytree(local, dst, dirs_exist_ok=True)
                    result["nas"] = dst
            except Exception:
                pass
        th = threading.Thread(target=to_nas, daemon=True)   # an unreachable NAS can take 20 s to say so
        th.start()
        th.join(30)
        say(f"title list backed up: {local}" + (f" and {result['nas']}" if result["nas"] else " (NAS not reachable)"))
        return result
