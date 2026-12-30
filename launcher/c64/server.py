"""The Commodore 64 side of the launcher, under /c64/: the games in the card's C64 folder, each started by one button.

A cartridge (.crt) goes into the core's drive 1 and starts by itself; a program (.prg) into drive 2, the same; a disk (.d64, .g64) into
drive 0, and then the C64 is made to load and start its first program (keys.py). All over WiFi (../board.py): this core, like the Amiga's,
doesn't mind the Pico using the card. Games are added and removed over FTP (addgame.py). The list is read from the card while the C64 or the Amiga runs, and kept for when an Acorn does."""
import ftplib
import json
import os
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler

from .. import board, paths
from . import addgame, gamepics
from .keys import GAP_S, HOLD_S, KEYS, RUN, SHIFT

HERE = os.path.dirname(os.path.abspath(__file__))
FOLDER = "C64"
KINDS = {"crt": ("cartridge", 1), "d64": ("disk", 0), "g64": ("disk", 0), "prg": ("program", 2)}     # what Play takes first; the core's drive
ORDER = list(KINDS)
CARD_OK = ("c64", "amiga", "a500")       # the machines that don't mind the card being used
BOOT_S = 4                      # from a reset until it takes keys


def games(names):
    """File names -> [{"title", "files": [{"file", "kind"}]}]: one game per name, its quickest form first."""
    found = {}
    for n in names:
        base, _, ext = n.rpartition(".")
        if base and ext.lower() in KINDS:
            found.setdefault(base.lower(), []).append((ORDER.index(ext.lower()), base, n))
    out = [{"title": min(f)[1], "files": [{"file": n, "kind": KINDS[ORDER[i]][0]} for i, _, n in sorted(f)]} for f in found.values()]
    return sorted(out, key=lambda g: g["title"].lower())


class Launcher:
    def __init__(self, pico):
        self.pico, self.steps = pico, []
        self.path = os.path.join(paths.C64_DATA, "files.json")
        self.names = []
        self.found, self.turn, self.finding = [], 0, threading.Lock()       # the last download looked at, and its number
        self.card = addgame.Card(self.ftp, FOLDER)
        self.pics, self.pics_path, self.fetching = {}, os.path.join(paths.C64_DATA, "pictures.json"), threading.Lock()
        self.pic_card, self.first_card = (addgame.Card(self.ftp, f) for f in (gamepics.FOLDER, gamepics.ORIGINALS))
        self.originals = {}
        if os.path.exists(self.pics_path):
            with open(self.pics_path, encoding="utf-8") as f:
                self.pics = gamepics.on_card(json.load(f))
        if os.path.exists(self.path):
            with open(self.path, encoding="utf-8") as f:
                self.names = json.load(f)

    def ask(self, line, on=("c64",)):
        reply = self.pico.command(line, on=on)
        if any(l.startswith(("ERROR", "usage")) for l in reply):
            raise RuntimeError(f"{line}: {' '.join(reply)}")
        return reply

    def folder(self, name):
        names = [l for l in self.ask(f"ls /{name}", on=CARD_OK) if not l.endswith("/")]
        if not names or not names[-1].startswith("OK"):         # (its last line, with the number of files)
            raise RuntimeError(f"the list of the card's {name} folder is not complete")
        return names[:-1]

    @staticmethod
    def remember(path, names):
        os.makedirs(paths.C64_DATA, exist_ok=True)
        with open(path + ".new", "w", encoding="utf-8") as f:
            json.dump(names, f)
        os.replace(path + ".new", path)

    def read_card(self):
        names = self.folder(FOLDER)
        if names != self.names:
            self.remember(self.path, names)
            self.names = names
        self.read_pictures()

    def read_pictures(self):
        pics = gamepics.on_card(self.folder(gamepics.FOLDER))
        self.originals = gamepics.on_card(self.folder(gamepics.ORIGINALS))
        if pics != self.pics:
            self.remember(self.pics_path, sorted(pics.values()))
            self.pics = pics

    # ---- pictures: on the card, with a copy here of each one shown
    def picture(self, title):
        name = self.pics.get(gamepics.key(title))
        if not name:
            return None
        with self.fetching:                             # one at a time: a page asks for many at once
            try:
                with open(gamepics.cached(name), "rb") as f:
                    return f.read()
            except OSError:
                pass
            try:
                data = self.pic_card.read(name)
            except (OSError, RuntimeError, EOFError, ftplib.Error):
                return None                             # an Acorn runs, or the board is off: later
            gamepics.keep(name, data)
            return data

    def set_picture(self, title, data=None, original=False):
        """data: the file sent; None takes the picture away; original: back to the first one."""
        name, data = gamepics.convert(title, data) if data else (None, None)
        if not self.pico.job.acquire(blocking=False):
            raise addgame.Problem("the board is still busy with the last request")
        try:
            m = self.pico.running()
            if m not in CARD_OK:
                raise addgame.Problem(f"the {board.MACHINES[m]} is running: change to the Commodore 64 or the Amiga first")
            there, key = self.folder(gamepics.FOLDER), gamepics.key(title)
            first = gamepics.on_card(self.folder(gamepics.ORIGINALS)).get(key)
            if original:
                if not first:
                    raise addgame.Problem("this game's original picture isn't on the card")
                name = first
                if not self.first_card.move(first, gamepics.FOLDER):
                    if first not in there:
                        raise addgame.Problem("the card didn't move the original picture")
                    self.first_card.delete(first)       # it is the present one already
                there.append(first)
            if name and name not in there:
                self.pic_card.make()
                self.pic_card.add(name, data)
            if data:
                gamepics.keep(name, data)
            old = sorted(n for n in there if n != name and key in gamepics.on_card([n]))
            if old and not first and not original:      # the first picture stays, to go back to
                self.first_card.make()
                if self.pic_card.move(old[-1], gamepics.ORIGINALS):
                    old.pop()
            for n in old:
                self.pic_card.delete(n)
            self.read_pictures()
        finally:
            self.pico.job.release()

    def view(self):
        """The page's list. It doesn't wait for a job, and an Acorn that runs is only asked its name."""
        got = {"machine": "", "busy": self.pico.job.locked(), "error": ""}
        if not got["busy"]:
            try:
                m = self.pico.running()
                got["machine"] = board.MACHINES[m]
                if m in CARD_OK:
                    self.read_card()
            except (OSError, RuntimeError) as e:
                got["error"] = str(e)
        return {**got, "games": [{**g, "picture": self.pics.get(gamepics.key(g["title"]), "")[-13:-5], "original": gamepics.key(g["title"]) in self.originals} for g in games(self.names)]}

    # ---- jobs, one at a time with the other sides' too
    def job(self, work):
        if not self.pico.job.acquire(blocking=False):
            return {"ok": False, "log": ["the board is still busy with the last request"]}
        self.steps = log = []
        try:
            work(log.append)
            return {"ok": True, "log": log}
        except (OSError, RuntimeError, EOFError, ftplib.Error) as e:
            return {"ok": False, "log": log + [str(e) or type(e).__name__]}
        finally:
            self.pico.job.release()

    def type(self, line):
        try:
            for c in line + "\n":
                usage, shift = KEYS[c]
                if shift:
                    self.ask(f"key {SHIFT:02x} down")
                    time.sleep(HOLD_S / 2)
                self.ask(f"key {usage:02x} down")
                time.sleep(HOLD_S)
                self.ask(f"key {usage:02x} up")
                if shift:
                    self.ask(f"key {SHIFT:02x} up")
                time.sleep(GAP_S)
        finally:
            self.ask("key release")                 # never leave a key down

    def play(self, file):
        kind, drive = KINDS[file.rpartition(".")[2].lower()]

        def work(say):
            if self.pico.switch("c64", say):
                time.sleep(BOOT_S)
            if drive == 0:
                say(f"disk: {file}")
                self.ask(f"mount 0 {FOLDER}/{file}")
            if drive != 1:                          # a cartridge, or a game that runs, would keep the C64 to itself
                say("restarting the C64")
                self.ask("eject 1")                 # (this restarts it, with or without a cartridge)
                time.sleep(BOOT_S)
            if drive:
                say(f"{kind}: {file}")
                self.ask(f"mount {drive} {FOLDER}/{file}")
            else:
                say("typing the load command")
                self.type(RUN)
                say("loading; it starts by itself")
        return self.job(work)

    def restart(self):
        def work(say):
            self.ask("eject 1")
            say("the C64 has restarted, without a cartridge")
        return self.job(work)

    # ---- games onto the card and off it
    def ftp(self):
        self.pico.require(CARD_OK)
        f = ftplib.FTP()
        f.connect(self.pico.addr(), 21, timeout=30)
        f.login("amiga", "x")
        return f

    def card_ready(self, say):
        """An Acorn restarts at every use of the card, so the C64 takes over first."""
        m = self.pico.running()
        if m not in CARD_OK:
            say(f"the {board.MACHINES[m]} can't run while the card is written: switching to the Commodore 64")
            self.pico.switch("c64", say)
            time.sleep(BOOT_S)

    def look(self, name, data):
        """What a download holds; kept here until the next one, so that adding needs only its number."""
        found = addgame.look(name, data)
        with self.finding:
            self.turn += 1
            self.found = found
            turn = self.turn
        return {"ok": True, "turn": turn, "files": [{k: v for k, v in f.items() if k != "data"} for f in found]}

    def add(self, turn, wanted):
        """wanted: [{"file": its place in the list, "title"}]"""
        with self.finding:
            if turn != self.turn:
                raise addgame.Problem("another file was chosen since: choose this one again")
            todo = [(self.found[w["file"]], " ".join(str(w["title"]).split())) for w in wanted if w["file"] >= 0]
        names = []
        for f, title in todo:
            addgame.check_name(title)
            if f["problem"]:
                raise addgame.Problem(f"{f['from']}: {f['problem']}")
            names.append(f"{title}.{f['ext']}")
        if not names or len({n.lower() for n in names}) != len(names):
            raise addgame.Problem("choose at least one, and give each file of the same kind its own name")

        def free():
            there = {n.lower() for n in self.names}
            for n in names:
                if n.lower() in there:
                    raise addgame.Problem(f"{n} is on the card already: choose another name")

        def work(say):
            if self.pico.running() not in CARD_OK:
                free()                                  # by the list we have: no change of machine for nothing
            self.card_ready(say)
            self.read_card()
            free()
            try:
                for (f, _), n in zip(todo, names):
                    say(f"copying {n} ({f['size'] // 1024} KB)")
                    self.card.add(n, f["data"])
                    say("read back: the same")
            finally:
                self.read_card()
            say("done: ready to play")
        return self.job(work)

    def remove(self, files):
        keep = os.path.join(paths.C64_DATA, "removed")

        def work(say):
            self.card_ready(say)
            inside = [l.split(": ", 1) for l in self.ask("drives", on=CARD_OK) if ": " in l]
            try:
                for n in files:
                    for drive, what in inside:
                        if what.lower() == f"{FOLDER}/{n}".lower():
                            say(f"taking {n} out of the C64")
                            self.ask(f"eject {int(drive)}", on=CARD_OK)
                    self.card.remove(n, keep)
                    say(f"{n} removed from the card")
            finally:
                self.read_card()
            say(f"a copy is on this PC, in {keep}")
        return self.job(work)


class Handler(BaseHTTPRequestHandler):
    launcher = None

    def _send(self, code, body, kind="application/json", keep="no-store"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind if kind.startswith("image/") else kind + "; charset=utf-8")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", keep)
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path = self.path.partition("?")[0]
        if path == "/":
            with open(os.path.join(HERE, "index.html"), "rb") as f:
                return self._send(200, f.read(), "text/html")
        if path == "/api/picture":                       # (its address has the version in it)
            data = self.launcher.picture(self._query("title"))
            return self._send(200, data, "image/webp", "private, max-age=31536000") if data else self._send(404, {"error": "no picture"})
        if path == "/api/games":
            return self._send(200, self.launcher.view())
        if path == "/api/progress":
            return self._send(200, {"steps": list(self.launcher.steps)})
        self._send(404, {"error": "not found"})

    def do_POST(self):
        # another web site's page can't send these types without asking first, so it can't start anything here
        path = self.path.partition("?")[0]
        if path in ("/api/look", "/api/picture") and self.headers.get_content_type() == "application/octet-stream":
            return self._file(path)
        if self.headers.get_content_type() != "application/json":
            return self._send(415, {"ok": False, "log": ["JSON only"]})
        try:
            b = json.loads(self.rfile.read(min(int(self.headers.get("Content-Length", 0)), 65536)) or b"{}")
            if self.path == "/api/play":
                if b["file"] not in [f["file"] for g in games(self.launcher.names) for f in g["files"]]:
                    raise ValueError("no such game")
                return self._send(200, self.launcher.play(b["file"]))
            if self.path == "/api/restart":
                return self._send(200, self.launcher.restart())
            if self.path == "/api/add":
                return self._send(200, self.launcher.add(b["turn"], b["files"]))
            if self.path == "/api/picture/remove":
                self.launcher.set_picture(self._title(b["title"]), None)
                return self._send(200, {"ok": True, "log": []})
            if self.path == "/api/picture/original":
                self.launcher.set_picture(self._title(b["title"]), original=True)
                return self._send(200, {"ok": True, "log": []})
            if self.path == "/api/remove":
                files = [f["file"] for g in games(self.launcher.names) for f in g["files"] if g["title"] == b["title"]]
                if not files:
                    raise ValueError("no such game")
                return self._send(200, self.launcher.remove(files))
        except addgame.Problem as e:
            return self._send(200, {"ok": False, "log": [str(e)]})
        except (OSError, RuntimeError, EOFError, ftplib.Error) as e:
            return self._send(200, {"ok": False, "log": [str(e) or type(e).__name__]})
        except (ValueError, KeyError, TypeError, IndexError) as e:
            return self._send(400, {"ok": False, "log": [f"bad request: {e}"]})
        self._send(404, {"ok": False, "log": ["not found"]})

    def _query(self, name):
        return urllib.parse.parse_qs(self.path.partition("?")[2]).get(name, [""])[0]

    def _title(self, title):
        if title not in [g["title"] for g in games(self.launcher.names)]:
            raise ValueError("no such game")
        return title

    def _file(self, path):
        """A download with games, or a game's picture."""
        most = addgame.MOST_IN if path == "/api/look" else gamepics.MOST_IN
        try:
            size = int(self.headers.get("Content-Length", 0))
            if not 0 < size <= most:
                self.close_connection = True            # (what it sends isn't read)
                raise addgame.Problem("this file is empty" if not size else f"larger than {most >> 20} MB")
            data = self.rfile.read(size)
            if len(data) != size:
                raise addgame.Problem("the file didn't arrive whole")
            if path == "/api/look":
                return self._send(200, self.launcher.look(self._query("name"), data))
            self.launcher.set_picture(self._title(self._query("title")), data)
            return self._send(200, {"ok": True, "log": []})
        except (RuntimeError, ValueError, OSError, EOFError, ftplib.Error) as e:
            return self._send(200, {"ok": False, "log": [str(e)]})

    def log_message(self, fmt, *args):
        pass
