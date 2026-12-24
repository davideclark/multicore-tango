"""The Acorn side: acorn-tango's web/server.py (at d537568) as a part of the multicore launcher, under /acorn/.

Changed from the original: one lock with the Amiga side (board.job), the machine that runs is asked over WiFi, files are found
through ../paths.py. The first added
disk makes a copy of the collection here: acorn-tango's stays as it is.
Notes, controls, descriptions and tested titles are kept beside this file, in git as they were there; favourites, machine
choices and own pictures in launcher/data/acorn (the first time: acorn-tango's).
"""
import base64
import ftplib
import json
import os
import re
import shutil
import threading
import time
from http.server import BaseHTTPRequestHandler
from urllib.parse import parse_qs, urlparse

from .. import paths
from . import adddisk
from . import atom
from . import instructions
from . import library
from . import media
from . import pico as picolink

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


# Programs whose line 0 must not run, and what to do instead. Airlift's line 0 runs INIT, a fast loader that reads the disk
# with OSWORD &7F after taking FILEV; MMFS answers OSWORD &7F only while FILEV is its own, so every load after that came
# back empty ("Bad program" after the title page). Without INIT, MMFS loads the files; AIR4 restores FSCV from where INIT
# would have kept it (&12CF), so that is set first. Checked on Acorn-1 by the user, 2026-12-21.
SKIP_LINE_0 = {(196, "$.AIRLIFT"): "?&12CF=?&21E:?&12D0=?&21F"}


# Disks whose programs re-initialise the filing system ROMs (OSBYTE &8F, service call 2) and then *DISC. After a power-up
# or hard Break (the launcher's full reset or Ctrl+Break), MMFS's service 2 marks a pending reset, and the *DISC then puts
# the card's default disks back in the drives: the next *LOAD finds nothing and the game hangs (Cholo, going through a
# door; checked on Acorn-1 2026-12-21). *FX253,0 makes the last Break a soft one, so MMFS keeps the inserted disks.
# Found by scanning the collection for that call: 121 (Cholo), 604 (Pipe Mania, Electron: not tried), 119 (Firetrack: its
# first level works without it, but it makes the call again later in its code, so it gets it too).
SOFT_BREAK_DISKS = {119, 121, 604}


def file_page(f):
    """PAGE for a BASIC file picked from a disk: where it was saved from, if that is a sensible address."""
    return f["load"] if f["load"] & 0xFF == 0 and 0xE00 <= f["load"] <= 0x7000 else 0x1900


def start_lines(disk, program=None, how=None, page=None, machine=None):
    """What to type to start something, and whether Shift+Break follows. All in one BASIC line: keys typed while a *DIN
    reads the card get lost, so separate lines need long pauses between them."""
    lines, boot = start_commands(disk, program, how, page)
    if boot and machine == "electron":
        # what Shift+Break would do, without relying on the Electron to notice Shift (Elite on 912 ended at the prompt)
        lines, boot = lines + [{1: "*LOAD !BOOT", 2: "*RUN !BOOT", 3: "*EXEC !BOOT"}[disk["opt"]]], False
    return [":".join(f'OS."{x[1:]}"' if x.startswith("*") else x for x in lines)], boot


def start_commands(disk, program, how, page):
    """The commands for that, one by one.
    A program on a second side runs from drive 2 with the first side in drive 0, as on a real double-sided disk."""
    n, first, second = disk["n"], disk.get("first"), disk.get("second")
    if first is not None:
        lines = [f"*DIN 0 {first}", f"*DIN 2 {n}", "*DRIVE 2"]
    else:
        lines = [f"*DIN 0 {n}"] + ([f"*DIN 2 {second}"] if second is not None else [])
    if n in SOFT_BREAK_DISKS:
        lines.append("*FX253,0")
    if program:
        name = f":{0 if first is None else 2}.{program}"
        # PAGE as the disks' menus do: machine code behind a BASIC program is called at fixed addresses. Short forms: less to type
        page = f"PA.=&{page:X}" if page else ""
        if how == "chain" and (n, program) in SKIP_LINE_0:
            # loaded at PAGE, TOP set (*LOAD doesn't), line 0 made a REM, then RUN
            f = next(x for x in disk["files"] if x["name"] == program)
            top, start = int(page[5:], 16) + f["size"], int(page[5:], 16)
            return lines + [SKIP_LINE_0[(n, program)], page, f"*LOAD {name} {start:X}",
                            f"?&12=&{top & 0xFF:X}:?&13=&{top >> 8:X}:?&{start + 4:X}=&F4:RUN"], False
        if how == "chain":
            return lines + [f'{page}:CH."{name}"' if page else f'CH."{name}"'], False
        lines = lines + ([page] if page else [])
        return lines + [f"*EXEC {name}" if how == "exec" else f"*RUN {name}"], False
    if disk["opt"] and first is None:
        return lines, True
    return lines + ["*EXEC !BOOT" if has_boot(disk) else "*CAT"], False


def has_boot(disk):
    return any(f["name"].upper() == "$.!BOOT" for f in disk["files"])


class Launcher:
    def __init__(self, path, board):
        self.path, self.board = path, board
        if not os.path.exists(paths.ACORN_DATA) and os.path.exists(os.path.join(paths.ACORN_WEB, "data")):
            os.makedirs(paths.ACORN_DATA)
            for name in ("prefs.json", "pictures.json", "pictures"):
                src, dst = os.path.join(paths.ACORN_WEB, "data", name), os.path.join(paths.ACORN_DATA, name)
                if os.path.isdir(src):
                    shutil.copytree(src, dst)
                elif os.path.exists(src):
                    shutil.copyfile(src, dst)
        self.added_path = os.path.join(HERE, "added.json")       # the disks the Add disk page put in: number -> machine, file, day
        self.added = {}
        if os.path.exists(self.added_path):
            with open(self.added_path, encoding="utf-8") as f:
                self.added = json.load(f)
        self.lib = library.Library(path, self.added)
        self.media = media.Media(HERE, paths.ACORN_DATA, paths.ACORN_WEB, self.save)
        self.read = {}                              # instructions already read from the disks
        self.pico = picolink.Pico(board)
        self.prefs_path = os.path.join(paths.ACORN_DATA, "prefs.json")
        self.prefs_lock = threading.Lock()
        self.prefs = {"favourites": [], "machines": {}}
        if os.path.exists(self.prefs_path):
            with open(self.prefs_path, encoding="utf-8") as f:
                self.prefs.update(json.load(f))
        self.notes_path = os.path.join(HERE, "notes.json")
        with open(self.notes_path, encoding="utf-8") as f:
            self.notes = json.load(f)
        self.controls_path = os.path.join(HERE, "controls.json")
        with open(self.controls_path, encoding="utf-8") as f:
            self.controls = json.load(f)
        self.tested_path = os.path.join(HERE, "tested.json")      # title -> the day it was found to work on the board
        self.tested = {}
        if os.path.exists(self.tested_path):
            with open(self.tested_path, encoding="utf-8") as f:
                self.tested = json.load(f)
        self.live = None                            # the title whose controls the Pico has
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

    @staticmethod
    def save(path, what):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".new", "w", encoding="utf-8", newline="\n") as f:
            json.dump(what, f, indent=1)
        os.replace(path + ".new", path)

    def save_prefs(self):
        self.save(self.prefs_path, self.prefs)

    def set_note(self, tid, text):
        self.title(tid)
        text = str(text).strip()[:2000]
        with self.prefs_lock:
            self.notes.pop(tid, None)
            if text:
                self.notes[tid] = text
            self.save(self.notes_path, dict(sorted(self.notes.items())))

    def set_picture(self, tid, data):
        self.title(tid)
        with self.prefs_lock:
            self.media.set_picture(tid, data)

    def set_about(self, tid, text):
        self.title(tid)
        with self.prefs_lock:
            self.media.set_about(tid, text)

    def instructions(self, t):
        if t["id"] not in self.read:
            d = self.lib.disks[t["disk"]]
            sides = [d] + [self.lib.disks[n] for n in (d.get("first"), d.get("second")) if n is not None]
            on = {s["n"] for s in sides}
            others = [o["title"] for o in self.lib.titles.values() if o["disk"] in on and o["id"] != t["id"] and o["section"] in ("beeb", "electron")]
            self.read[t["id"]] = instructions.find(self.path, sides, t, others)
        return self.read[t["id"]]

    def control(self, tid, player=None, inp=None, target=None):
        """Map one input of a title's controls, unmap it (no target), or clear them all (no input); at once if it runs."""
        self.title(tid)
        if inp is not None and (str(player) not in PAD_PORT or inp not in PAD_INPUTS):
            raise ValueError("no such player or input")
        if target is not None and (inp is None or not re.fullmatch(PAD_TARGET, str(target))):
            raise ValueError("no such key or joystick action")
        with self.prefs_lock:
            maps = {p: dict(m) for p, m in self.controls.get(tid, {}).items()} if inp is not None else {}
            if inp is not None:
                one = maps.setdefault(str(player), {})
                one.pop(inp, None)
                if target is not None:
                    one[inp] = target
            maps = {p: m for p, m in sorted(maps.items()) if m}
            self.controls.pop(tid, None)
            if maps:
                self.controls[tid] = maps
            self.save(self.controls_path, dict(sorted(self.controls.items())))
        return self.use_controls(tid) if self.live == tid else {"ok": True, "log": ["saved"]}

    def send_controls(self, tid, log):
        """The Pico forgets them when it restarts (power, another machine)."""
        self.live = None
        commands = ["padmap clear"] + [f"padmap set {PAD_PORT[p]} {i} {t}" for p, m in self.controls.get(tid, {}).items() for i, t in m.items()]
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
        self.title(tid)
        with self.prefs_lock:
            self.prefs["favourites"] = [x for x in self.prefs["favourites"] if x != tid] + ([tid] if on else [])
            self.save_prefs()
            return self.prefs["favourites"]

    def set_tested(self, tid, on):
        self.title(tid)
        with self.prefs_lock:
            self.tested.pop(tid, None)
            if on:
                self.tested[tid] = time.strftime("%Y-%m-%d")
            self.save(self.tested_path, dict(sorted(self.tested.items())))
            return self.tested

    def choose(self, tid, machine):
        t = self.title(tid)
        if machine not in DISK_MACHINES or t["disk"] is None:
            raise ValueError("no such machine")
        with self.prefs_lock:
            self.prefs["machines"].pop(tid, None)
            if machine != t["machine"]:
                self.prefs["machines"][tid] = machine
            self.save_prefs()

    def title(self, tid):
        t = self.lib.titles.get(tid)
        if t is None:
            raise ValueError("no such title")
        return t

    def pad_view(self, t):
        return {"controls": self.controls.get(t["id"], {}), "live": self.live == t["id"]}

    def view(self, t):
        more = {**self.pad_view(t), **self.media.view(t["id"]), "instructions": self.instructions(t) if t["disk"] is not None else ""}
        if t["disk"] is None:                       # an Atom title: no disk, no choice of machine
            return {**t, **more, "howto": self.notes.get(t["id"], ""), "machine_default": "atom", "machine_now": "atom", "disk_name": "",
                    "second": None, "first": None, "files": [], "others": [], "starts": False}
        d = self.lib.disks[t["disk"]]
        files = [{"name": f["name"], "how": "chain" if f["basic"] else "run", "size": f["size"],
                  "runs": f["basic"] or 0x100 <= f["exec"] < 0x8000} for f in d["files"]]
        others = [{"id": o["id"], "title": o["title"]} for o in self.lib.titles.values()
                  if o["disk"] == t["disk"] and o["id"] != t["id"] and o["section"] in ("beeb", "electron")]
        return {**t, **more, "howto": self.notes.get(t["id"], ""), "machine_default": t["machine"], "machine_now": self.prefs["machines"].get(t["id"], t["machine"]),
                "disk_name": d["name"], "second": d.get("second"), "first": d.get("first"), "files": files,
                "others": sorted(others, key=lambda o: o["title"].lower()), "starts": bool(d["opt"]) or has_boot(d)}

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
        if not self.busy.acquire(blocking=False):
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

    def start(self, tid, mode="play", file=None):
        t = self.title(tid)
        disk = self.lib.disks.get(t["disk"])
        machine = self.prefs["machines"].get(tid, t["machine"])
        if disk is None:
            lines, boot = [f"*CWD {atom.FOLDER}", f"*RUN {t['program']}"], False
        elif file is not None:
            f = next((x for x in disk["files"] if x["name"] == file), None)
            if f is None:
                raise ValueError("no such file")
            lines, boot = start_lines(disk, file, "chain", file_page(f)) if f["basic"] else start_lines(disk, file, "run")
        elif mode == "disk":
            lines, boot = start_lines(disk, machine=machine)
        else:
            lines, boot = start_lines(disk, t["program"], t["how"], t["page"], machine)

        def work(log):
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
            time.sleep(BOOT_WAIT[machine])
            for i, line in enumerate(lines):
                log(line)
                self.pico.type(line, machine)
                if boot or i + 1 < len(lines):      # nothing is typed after the last one
                    time.sleep(LINE_WAIT[machine])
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
            time.sleep(BOOT_WAIT[machine])
            for line in JOYSTICK_TEST:
                log(line)
                self.pico.type(line, machine)
        return self.act(work)

    # ---- adding a disk image to the collection (adddisk.py)
    def disk_preview(self, filename, data, electron, name):
        """What adding would do, from the PC's copy alone (nothing written, the board not asked)."""
        try:
            raw = base64.b64decode(data)
            slots = adddisk.plan(filename, raw, electron, name, None, adddisk.tables(adddisk.Local(self.path)))
            return {"ok": True, "name": adddisk.default_name(filename, slots[0][2]) if not name else adddisk.clean(name),
                    "slots": [{"n": n, "name": nm} for n, nm, _ in slots]}
        except adddisk.Problem as e:
            return {"ok": False, "log": [str(e)]}

    def add_disk(self, filename, data, electron, name):
        raw = base64.b64decode(data)
        added = []

        def work(log):
            try:
                acorn = self.board.running() in picolink.MACHINES         # (this also checks that it is our board)
                host = self.board.addr()
                self.board.close()
                if self.path != paths.OUR_COLLECTION:
                    log("making this launcher's own copy of the disk collection")
                    shutil.copyfile(self.path, paths.OUR_COLLECTION + ".new")
                    os.replace(paths.OUR_COLLECTION + ".new", paths.OUR_COLLECTION)
                    self.path = paths.OUR_COLLECTION
                added.extend(adddisk.add(filename, raw, electron, name, host, self.path, True, log))
            except (adddisk.Problem, OSError, RuntimeError, ftplib.Error) as e:
                raise picolink.PicoError(str(e))
            for n, nm in added:
                self.added[str(n)] = {"name": nm, "machine": "electron" if electron else "beeb", "file": filename,
                                      "day": time.strftime("%Y-%m-%d")}
            self.save(self.added_path, dict(sorted(self.added.items(), key=lambda x: int(x[0]))))
            self.lib = library.Library(self.path, self.added)
            log("the disk is in the launcher's More and Disks lists" + ("; the machine starts afresh in a few seconds" if acorn else ""))
        r = self.act(work)
        ids = {t["disk"]: t["id"] for t in self.lib.titles.values() if t.get("added")}
        r["added"] = [{"n": n, "name": nm, "id": ids.get(n, f"disks/disk{n}")} for n, nm in added]
        return r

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
        return {"connected": self.pico.connected(), "busy": self.busy.locked(), "machine": machine,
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

    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        l = self.launcher
        try:
            if u.path == "/":
                with open(os.path.join(HERE, "index.html"), "rb") as f:
                    return self._send(200, f.read(), "text/html")
            if u.path.startswith("/pic/"):          # a picture's name is made from its contents, so it never changes
                pic = l.media.file(*u.path.split("/")[2:4]) if u.path.count("/") == 3 else None
                return self._send(200, *pic, cache="max-age=31536000, immutable") if pic else self._send(404, {"error": "no such picture"})
            if u.path == "/api/sections":
                keep = ("id", "section", "title", "publisher", "disk", "folder", "note", "added")
                return self._send(200, {"sections": [{**s, "titles": [{**{k: t[k] for k in keep if k in t}, "pic": l.media.picture(t["id"])} for t in s["titles"]]}
                                                     for s in l.lib.sections()], "favourites": l.prefs["favourites"],
                                         "tested": l.tested})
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
                r = {"ok": True, "pic": l.media.picture(b["id"])}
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
