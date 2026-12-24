"""The Acorn side of the multicore launcher, under /acorn/ (from acorn-tango's web/server.py at d537568).

The titles, with their notes, controls, texts, pictures and start lines, are the list on the board's card (cardlist.py): any launcher can
change it. One lock with the Amiga side (board.job); the machine that runs is asked over WiFi; keys go over Bluetooth (pico.py)."""
import base64
import contextlib
import ftplib
import json
import os
import re
import threading
import time
from http.server import BaseHTTPRequestHandler
from urllib.parse import parse_qs, urlparse

from .. import paths
from ..amiga import pictures
from . import adddisk
from . import cardlist
from . import pico as picolink
from . import records

HERE = os.path.dirname(os.path.abspath(__file__))
BOOT_WAIT = {"beeb": 2.5, "master": 3.5, "electron": 3.0, "atom": 3.0}      # seconds from Ctrl+Break to the BASIC prompt, with room
DISK_MACHINES = ("beeb", "master", "electron")                  # the Atom can't read these disks
# shows what the Beeb or Master sees: the fire buttons (1 = joystick 1, 2 = joystick 2, 3 = both), then joystick 1's
# left/right (left 255, right 0) and up/down (up 255, down 0), about 128 in the middle
JOYSTICK_TEST = ('10 CLS:PRINT TAB(0,4)"FIRE  LEFT/RIGHT  UP/DOWN"',
                 '20 PRINT TAB(0,6);ADVAL(0)AND3;TAB(6,6);ADVAL(1)DIV256;"   ";TAB(18,6);ADVAL(2)DIV256;"   ":GOTO 20', "RUN")
# after a line, until the next can be typed: the Atom has no keyboard buffer, so the card must be done first
LINE_WAIT = {"beeb": 0.3, "master": 0.3, "electron": 0.3, "atom": 1.5}
FULL_RESET = ("beeb", "master", "electron")                     # these get their ROMs afresh before a game: after Citadel the Beeb had lost BASIC ("Language?");
# the Electron also keeps its F1-F4 speed (and memory board mode) through Ctrl+Break: Elite gave "Bad command" there after a while
COPRO = ("beeb", "master")
FULL_RESET_WAIT = 0.5                                           # for copying the ROMs, on top of BOOT_WAIT
DIN_WAIT = 1.2                                                  # a *DIN has finished with the card
# the controller's inputs as the Pico names them (padmap.c); what each can do: an Acorn key (USB usage in hex, sent to the
# core as it is) or a joystick action. The Pico's port 2 is the Acorns' joystick 1
PAD_INPUTS = ("up", "down", "left", "right", "lup", "ldown", "lleft", "lright", "cross", "circle", "square", "triangle",
              "l1", "r1", "l2", "r2", "l3", "r3", "share")
PAD_TARGET = r"0[4-9a-f]|[1-5][0-9a-f]|6[0-5]|e[0-7]|up|down|left|right|fire"
PAD_PORT = {"1": "2", "2": "1"}
BREAKS = {"break": ("Break", 0), "ctrl": ("Ctrl+Break", picolink.CTRL), "shift": ("Shift+Break", picolink.SHIFT)}


class Launcher:
    def __init__(self, board, card):
        self.board, self.card = board, card             # card: cardlist.AcornCard
        self.pico = picolink.Pico(board)
        self.live = None                            # the title whose controls the Pico has
        self.tabs = None                            # (when, the catalogue of BEEB.MMB)
        self.busy = board.job                       # one job at a time, the Amiga side's included
        self.error = ""
        self.steps = []                             # what the job that runs (or the last one) has done so far

    def connect_early(self):
        """A title's page is open: Play is likely next, and finding the board over Bluetooth takes seconds."""
        def work():
            try:
                self.pico.connect()
            except picolink.PicoError:
                pass                                # Play tries again, and says so
        if not self.pico.connected() and not self.busy.locked():
            threading.Thread(target=work, daemon=True).start()

    def wait_for(self, machine, what):
        """boot, line: seconds, from the card's system.json; its values here when there is none."""
        have = self.card.system_.get("machines", {}).get(machine, {}).get(what)
        return have if have is not None else {"boot": BOOT_WAIT, "line": LINE_WAIT}[what][machine]

    def set_note(self, tid, text):
        self.card.change(tid, "notes", str(text).strip()[:2000])

    def set_picture(self, tid, data):
        """data: a data URL = the user's own; "" = no picture; None = back to the first one."""
        if data:
            m = re.fullmatch(r"data:image/(?:webp|png|jpeg);base64,([A-Za-z0-9+/=]+)", str(data))
            raw = base64.b64decode(m[1]) if m else b""
            if not raw.startswith((b"RIFF", b"\x89PNG\r\n\x1a\n", b"\xff\xd8\xff")):
                raise ValueError("not a picture")
            data = self.card.keep_picture(raw)
        elif data is None and not self.has_first(self.title(tid)):
            raise ValueError("no original picture")
        self.card.change(tid, "media", data)

    def set_about(self, tid, text):
        text = str(text).strip()[:4000]
        self.card.change(tid, "about", "" if text == self.title(tid)["rec"].get("wiki", {}).get("text") else text)

    def control(self, tid, player=None, inp=None, target=None):
        """Map one input of a title's controls, unmap it (no target), or clear them all (no input); at once if it runs."""
        rec = self.title(tid)["rec"]
        if inp is not None and (str(player) not in PAD_PORT or inp not in PAD_INPUTS):
            raise ValueError("no such player or input")
        if target is not None and (inp is None or not re.fullmatch(PAD_TARGET, str(target))):
            raise ValueError("no such key or joystick action")
        maps = {p: dict(m) for p, m in rec.get("controls", {}).items()} if inp is not None else {}
        if inp is not None:
            one = maps.setdefault(str(player), {})
            one.pop(inp, None)
            if target is not None:
                one[inp] = target
        self.card.change(tid, "controls", {p: m for p, m in sorted(maps.items()) if m})
        return self.use_controls(tid) if self.live == tid else {"ok": True, "log": ["saved"]}

    def send_controls(self, tid, log):
        """The Pico forgets them when it restarts (power, another machine)."""
        self.live = None
        commands = ["padmap clear"] + [f"padmap set {PAD_PORT[p]} {i} {t}" for p, m in self.title(tid)["rec"].get("controls", {}).items() for i, t in m.items()]
        for c in commands:
            r = self.pico.command(c)
            if not r.startswith("OK"):
                raise picolink.PicoError(f"{c}: {r}")
        log(f"controls: {len(commands) - 1} mapped" if len(commands) > 1 else "controls: none mapped")
        self.live = tid

    def use_controls(self, tid):
        self.title(tid)
        return self.act(lambda log: self.send_controls(tid, log))

    def favourite(self, tid, on):
        self.card.change(tid, "fav", bool(on))
        return self.card.favourites

    def set_tested(self, tid, on):
        self.card.change(tid, "tested", time.strftime("%Y-%m-%d") if on else None)
        return self.tested()

    def tested(self):
        return {i: t["rec"]["tested"] for i, t in self.card.titles.items() if t["rec"].get("tested")}

    def choose(self, tid, machine):
        rec = self.title(tid)["rec"]
        if machine not in DISK_MACHINES or rec["section"] == "atom":
            raise ValueError("no such machine")
        self.card.change(tid, "machine", None if machine == rec["profile"] else machine)

    def title(self, tid):
        t = self.card.titles.get(tid)
        if t is None:
            raise ValueError("no such title")
        return t

    # ---- the list for the page
    SECTIONS = (("beeb", "Beeb games"), ("electron", "Electron games"), ("atom", "Atom"), ("more", "Demos, magazines and more"))

    @staticmethod
    def has_first(t):
        """Is there an original picture beside the user's, or will there be one?"""
        m = t["rec"].get("media") or {}
        return bool(m.get("first") or ("own" in t and m.get("shot")))

    def picture(self, t):
        m = t["rec"].get("media") or {}
        own = t.get("own", False)                       # not on the card yet
        if own:
            return f"/acorn/pic/own/{own}"
        if own is None and m.get("first"):
            return f"/acorn/lib/{os.path.dirname(m['shot'])}/first.webp" if m.get("shot") else f"/acorn/lib/{self.media_dir(t)}/first.webp"
        return f"/acorn/lib/{m['shot']}?s={m.get('stamp', '')}" if m.get("shot") and own != "" else ""

    @staticmethod
    def media_dir(t):
        return cardlist.librecord.media_dir(t["rec"]["section"], t["rec"]["entry"])

    def row(self, t):
        rec = t["rec"]
        disk = rec["entry"] if rec["section"] == "disks" else rec.get("disk")
        folder = records.letter("beeb", rec["title"], None)
        return {"id": t["id"], "section": "more" if rec["section"] == "disks" else rec["section"], "title": rec["title"], "publisher": rec.get("publisher", ""),
                "disk": disk, "folder": "0-9" if folder == "0" else folder, "pic": self.picture(t), **({"added": True} if rec.get("added") else {})}

    def sections(self):
        by = {s: [] for s, _ in self.SECTIONS}
        for t in list(self.card.titles.values()):
            if t["rec"]["section"] != "disks" or t["rec"].get("more"):
                x = self.row(t)
                by[x["section"]].append(x)
        return [{"id": s, "name": name, "titles": sorted(by[s], key=lambda x: (x["folder"] != "0-9", x["title"].lower()))} for s, name in self.SECTIONS]

    def disk_of(self, rec):
        """The record of the title's disk; {} for the Atom."""
        if rec["section"] == "disks":
            return rec
        t = self.card.titles.get(f"disks/{rec.get('disk')}")
        return t["rec"] if t and not t["rec"].get("adding") else {}

    @staticmethod
    def start_of(rec, machine):
        return rec.get("start_electron", rec["start"]) if machine == "electron" else rec["start"]

    def machine_of(self, rec):
        return rec.get("machine", rec["profile"])

    def pad_view(self, t):
        return {"controls": t["rec"].get("controls", {}), "live": self.live == t["id"]}

    def view(self, t):
        rec, now = t["rec"], self.machine_of(t["rec"])
        d, wiki, mine = self.disk_of(rec), rec.get("wiki") or {}, rec.get("about")
        start = self.start_of(rec, now)
        lists = start["type"][-1].endswith('OS."CAT"')
        others = [{"id": o["id"], "title": o["rec"]["title"]} for o in list(self.card.titles.values())
                  if rec["section"] != "atom" and o["rec"].get("disk") == self.row(t)["disk"] and o["id"] != t["id"]]
        return {**self.row(t), **self.pad_view(t), "genre": rec.get("genre"), "collections": rec.get("collections"),
                "pic_own": "own" in t or bool((rec.get("media") or {}).get("phone_files")), "pic_fetched": self.has_first(t),
                "about": mine or wiki.get("text", ""), "about_own": bool(mine), "about_url": "" if mine else wiki.get("url", ""),
                "about_page": "" if mine else wiki.get("title", ""), "instructions": rec.get("instructions", ""), "howto": rec.get("notes", ""),
                "machine_default": rec["profile"], "machine_now": now, "disk_name": d.get("name", ""), "second": d.get("second"), "first": d.get("first"),
                "files": [{"name": f[0], "how": "chain" if f[4] else "run", "size": f[1], "runs": records.file_runs(f)} for f in d.get("files", [])],
                "others": sorted(others, key=lambda o: o["title"].lower()), "plays": not lists,
                "own_menu": bool(d) and rec["section"] != "disks" and self.start_of(d, now) != start
                and not self.start_of(d, now)["type"][-1].endswith('OS."CAT"')}

    # ---- things that act on the board: one at a time, each answers with what was done
    def act(self, work):
        t0 = time.time()
        r = self._act(work)
        if r["log"]:                                # when something acted on the board, and what: launcher/data/acorn/actions.log
            path = os.path.join(paths.ACORN_DATA, "actions.log")
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "a", encoding="utf-8") as f:
                f.write(f"{time.strftime('%Y-%m-%d %H:%M:%S')} {'ok' if r['ok'] else 'FAILED'} ({time.time() - t0:.1f} s): {' / '.join(r['log'])}\n")
        return r

    def _act(self, work):
        log = []
        if not self.busy.acquire(timeout=20 if self.card.saving else 0):      # a save takes a second or two
            return {"ok": False, "log": ["the board is still busy with the last request"]}
        self.steps = log
        try:
            with self.pico.lock:
                work(log.append)
            self.error = ""
            return {"ok": True, "log": log}
        except picolink.PicoError as e:
            self.error = str(e)
            return {"ok": False, "log": log + [str(e)]}
        finally:
            self.busy.release()

    def copro_off(self, log):
        """The games are for the machine without its co-processor. Takes effect at the next full reset; the choice saved
        in the Pico stays, so the machine has it again when it is next started without the launcher."""
        if "C=1" not in self.pico.command("set").split():
            return False
        log("co-processor off")
        r = self.pico.command("set C 0")
        if not r.startswith("OK"):
            raise picolink.PicoError(f"co-processor: {r}")
        return True

    def full_reset(self, log):
        log("full reset")
        self.pico.full_reset()
        time.sleep(FULL_RESET_WAIT)

    def save_first(self, log):
        """What waits for the card because the Atom runs: now is the moment, it is about to restart anyway."""
        if self.card.pending:
            log("saving to the card")
            if not self.card.flush(force=True):
                log(f"not saved yet: {self.card.why}")

    def start(self, tid, mode="play", file=None):
        rec = self.title(tid)["rec"]
        machine, d = self.machine_of(rec), self.disk_of(rec)
        if file is not None:
            lines, boot = [records.file_line(d, file)], False
        else:
            s = self.start_of(d if mode == "disk" and d else rec, machine)
            lines, boot = s["type"], s.get("shift", False)

        def work(log):
            self.save_first(log)
            switched = self.pico.switch(machine, log)       # a core just loaded has fresh ROMs
            copro = machine in COPRO and self.copro_off(log)
            self.live = None
            self.pico.command("padmap clear")       # the last game's controls would press keys into this
            # out of whatever runs now, to a fresh BASIC prompt
            if machine in FULL_RESET and (copro or not switched):
                self.full_reset(log)
            else:
                log("Break" if machine == "atom" else "Ctrl+Break")
                self.pico.reset(machine)
            time.sleep(self.wait_for(machine, "boot"))
            for i, line in enumerate(lines):
                log(line)
                self.pico.type(line, machine)
                if boot or i + 1 < len(lines):      # nothing is typed after the last one
                    time.sleep(self.wait_for(machine, "line"))
            if boot:
                time.sleep(DIN_WAIT * lines[-1].count("DIN "))      # not while it still uses the card
                log("Shift+Break")
                self.pico.press_break(picolink.SHIFT)
            self.send_controls(tid, log)
        return self.act(work)

    def machine(self, name):
        if name not in picolink.MACHINES:
            raise ValueError("no such machine")

        def work(log):
            self.save_first(log)
            if not self.pico.switch(name, log):
                log(f"already running: {name}")
        return self.act(work)

    def joystick_test(self):
        def work(log):
            machine = self.pico.running()
            if machine not in ("beeb", "master"):
                machine = "beeb"
                self.pico.switch(machine, log)
            self.live = None
            self.pico.command("padmap clear")
            log("Ctrl+Break")
            self.pico.reset()
            time.sleep(self.wait_for(machine, "boot"))
            for line in JOYSTICK_TEST:
                log(line)
                self.pico.type(line, machine)
        return self.act(work)

    def save_now(self):
        def work(log):
            self.save_first(log)
            if self.card.pending:
                raise picolink.PicoError("still waiting to be saved")
            log("saved")
        return self.act(work)

    # ---- adding a disk image to the collection (adddisk.py)
    def _card(self, write, work):
        """work(log, card): something with BEEB.MMB on the card."""
        def job(log):
            try:
                with self.card.writing(force=True) if write else contextlib.nullcontext():
                    self.board.require_card(write, force=write)      # (this also checks that it is our board)
                    c = adddisk.Card(self.board.addr())
                    try:
                        work(log, c)
                    finally:
                        c.close()
                        self.card.load()
            except (adddisk.Problem, cardlist.Changed, OSError, EOFError, RuntimeError, ftplib.Error) as e:
                raise picolink.PicoError(str(e))
        return self.act(job)

    def disk_preview(self, filename, data, electron, name):
        """What adding would do; the card's catalogue is read once and kept for a few minutes."""
        try:
            raw = base64.b64decode(data)
            adddisk.sides(filename, raw)
            if not self.tabs or time.time() - self.tabs[0] > 300:
                r = self._card(False, lambda log, c: setattr(self, "tabs", (time.time(), adddisk.tables(c))))
                if not r["ok"]:
                    return r
            slots = adddisk.plan(filename, raw, electron, name, self.tabs[1], adddisk.taken(self.card))
            return {"ok": True, "name": adddisk.default_name(filename, slots[0][2]) if not name else adddisk.clean(name),
                    "slots": [{"n": n, "name": nm} for n, nm, _ in slots]}
        except adddisk.Problem as e:
            return {"ok": False, "log": [str(e)]}

    def add_disk(self, filename, data, electron, name):
        ids = []
        self.tabs = None
        r = self._card(True, lambda log, c: ids.append(adddisk.add(self.card, c, filename, base64.b64decode(data), electron, name, log)))
        return {**r, "added": ids}

    def finish_disk(self, numbers):
        if numbers not in adddisk.unfinished(self.card):
            raise ValueError("nothing to finish")
        ids = []
        self.tabs = None
        r = self._card(True, lambda log, c: ids.append(adddisk.finish(self.card, c, numbers, log)))
        return {**r, "added": [i for i in ids if i]}

    def reset(self, how):
        label, modifier = BREAKS[how]

        def work(log):
            if how == "ctrl":
                machine = self.pico.running()
                if machine in FULL_RESET:
                    self.full_reset(log)
                else:
                    log(label)
                    self.pico.reset(machine)
            else:
                log(label)
                self.pico.press_break(modifier)
        return self.act(work)

    def state(self, connect):
        if connect:
            self.act(lambda log: self.pico.running())
        firmware = next((x.split(":", 1)[1].strip() for x in self.pico.version.splitlines() if x.startswith("firmware:")), "")
        try:
            machine = self.board.running(fresh=False)
        except Exception:                               # not on WiFi, or changing: what Bluetooth said last
            machine = self.pico.machine
        self.card.poll()
        return {"card": self.card.state(), "unfinished": adddisk.unfinished(self.card), "connected": self.pico.connected(), "busy": self.busy.locked() and not self.card.saving, "machine": machine,
                "firmware": firmware, "error": self.error, "system": self.board.name}


class Handler(BaseHTTPRequestHandler):
    launcher = None

    def _send(self, code, body, kind="application/json", cache="no-store"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind if kind.startswith("image/") else kind + "; charset=utf-8")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", cache)
        self.end_headers()
        self.wfile.write(data)

    def _picture(self, l, path):
        """One of the list's, or the user's own that isn't on the card yet. Its address changes with the picture."""
        kind = {"webp": "image/webp", "png": "image/png", "jpg": "image/jpeg"}.get(path.rsplit(".", 1)[-1])
        try:
            if path.startswith("/lib/"):
                p = l.card.media(path[5:]) if kind else None
            else:
                p = os.path.join(l.card.own, path[9:]) if re.fullmatch(r"[0-9a-f]{16}\.(webp|png|jpg)", path[9:]) else None
        except pictures.Pending:
            return self._send(503, {"error": "on its way"})         # the page asks again
        if not p or not os.path.exists(p):
            return self._send(404, {"error": "no such picture"})
        with open(p, "rb") as f:
            return self._send(200, f.read(), kind, cache="max-age=31536000, immutable")

    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        l = self.launcher
        try:
            if u.path == "/":
                with open(os.path.join(HERE, "index.html"), "rb") as f:
                    return self._send(200, f.read(), "text/html")
            if u.path.startswith(("/pic/own/", "/lib/")):
                return self._picture(l, u.path)
            if u.path == "/api/sections":
                return self._send(200, {"sections": l.sections(), "favourites": l.card.favourites, "tested": l.tested(), "changes": l.card.changes})
            if u.path == "/api/progress":
                return self._send(200, {"connected": l.pico.connected(), "steps": list(l.steps) if l.busy.locked() else []})
            if u.path == "/api/title":
                l.connect_early()
                return self._send(200, l.view(l.title(q.get("id", ""))))
            if u.path == "/api/state":
                return self._send(200, l.state(q.get("connect") == "1"))
            self._send(404, {"error": "not found"})
        except ValueError as e:
            self._send(404, {"error": str(e)})

    def do_POST(self):
        l = self.launcher
        try:
            # another web site's page can't send this type without asking first, so it can't press keys here
            if self.headers.get("Content-Type", "").split(";")[0] != "application/json":
                return self._send(415, {"ok": False, "log": ["JSON only"]})
            path = urlparse(self.path).path
            most = 4000000 if path in ("/api/picture", "/api/disk/add", "/api/disk/preview") else 65536
            b = json.loads(self.rfile.read(min(int(self.headers.get("Content-Length", 0)), most)) or b"{}")
            if path == "/api/play":
                r = l.start(b["id"], b.get("mode", "play"), b.get("file"))
            elif path == "/api/machine":
                r = l.machine(b["machine"])
            elif path == "/api/reset":
                r = l.reset(b["how"])
            elif path == "/api/joystick":
                r = l.joystick_test()
            elif path == "/api/tested":
                r = {"ok": True, "tested": l.set_tested(b["id"], b["on"])}
            elif path == "/api/fav":
                r = {"ok": True, "favourites": l.favourite(b["id"], b["on"])}
            elif path == "/api/control":
                r = l.control(b["id"], b.get("player"), b.get("input"), b.get("target"))
            elif path == "/api/controls/send":
                r = l.use_controls(b["id"])
            elif path == "/api/picture":
                l.set_picture(b["id"], b["data"])
                r = {"ok": True, "pic": l.picture(l.title(b["id"]))}
            elif path == "/api/about":
                l.set_about(b["id"], b["text"])
                r = {"ok": True}
            elif path == "/api/note":
                l.set_note(b["id"], b["text"])
                r = {"ok": True}
            elif path == "/api/disk/preview":
                r = l.disk_preview(b["file"], b["data"], bool(b.get("electron")), b.get("name", ""))
            elif path == "/api/disk/add":
                r = l.add_disk(b["file"], b["data"], bool(b.get("electron")), b.get("name", ""))
            elif path == "/api/disk/finish":
                r = l.finish_disk(b["disks"])
            elif path == "/api/save":
                r = l.save_now()
            elif path == "/api/choose":
                l.choose(b["id"], b["machine"])
                r = {"ok": True}
            else:
                return self._send(404, {"ok": False, "log": ["not found"]})
            self._send(200, r)
        except (ValueError, KeyError) as e:
            self._send(400, {"ok": False, "log": [f"bad request: {e}"]})

    def log_message(self, fmt, *args):
        pass
