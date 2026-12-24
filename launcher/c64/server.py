"""The Commodore 64 side of the launcher, under /c64/: the games in the card's C64 folder, each started by one button.

A cartridge (.crt) goes into the core's drive 1 and starts by itself; a program (.prg) into drive 2, the same; a disk (.d64, .g64) into
drive 0, and then the C64 is made to load and start its first program (keys.py). All over WiFi (../board.py): this core, like the Amiga's,
doesn't mind the Pico using the card. The list is read from the card while the C64 or the Amiga runs, and kept for when an Acorn does."""
import json
import os
import time
from http.server import BaseHTTPRequestHandler

from .. import board, paths
from .keys import GAP_S, HOLD_S, KEYS, RUN, SHIFT

HERE = os.path.dirname(os.path.abspath(__file__))
FOLDER = "C64"
KINDS = {"crt": ("cartridge", 1), "d64": ("disk", 0), "g64": ("disk", 0), "prg": ("program", 2)}     # what Play takes first; the core's drive
ORDER = list(KINDS)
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
        if os.path.exists(self.path):
            with open(self.path, encoding="utf-8") as f:
                self.names = json.load(f)

    def ask(self, line, on=("c64",)):
        reply = self.pico.command(line, on=on)
        if any(l.startswith(("ERROR", "usage")) for l in reply):
            raise RuntimeError(f"{line}: {' '.join(reply)}")
        return reply

    def read_card(self):
        names = [l for l in self.ask(f"ls /{FOLDER}", on=("c64", "amiga")) if not l.endswith("/")]
        if not names or not names[-1].startswith("OK"):         # (its last line, with the number of files)
            raise RuntimeError("the list of the card's C64 folder is not complete")
        names.pop()
        if names != self.names:
            os.makedirs(paths.C64_DATA, exist_ok=True)
            with open(self.path + ".new", "w", encoding="utf-8") as f:
                json.dump(names, f)
            os.replace(self.path + ".new", self.path)
            self.names = names

    def view(self):
        """The page's list. It doesn't wait for a job, and an Acorn that runs is only asked its name."""
        got = {"machine": "", "busy": self.pico.job.locked(), "error": ""}
        if not got["busy"]:
            try:
                m = self.pico.running()
                got["machine"] = board.MACHINES[m]
                if m in ("c64", "amiga"):
                    self.read_card()
            except (OSError, RuntimeError) as e:
                got["error"] = str(e)
        return {**got, "games": games(self.names)}

    # ---- jobs, one at a time with the other sides' too
    def job(self, work):
        if not self.pico.job.acquire(blocking=False):
            return {"ok": False, "log": ["the board is still busy with the last request"]}
        self.steps = log = []
        try:
            work(log.append)
            return {"ok": True, "log": log}
        except (OSError, RuntimeError) as e:
            return {"ok": False, "log": log + [str(e)]}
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


class Handler(BaseHTTPRequestHandler):
    launcher = None

    def _send(self, code, body, kind="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind + "; charset=utf-8")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path = self.path.partition("?")[0]
        if path == "/":
            with open(os.path.join(HERE, "index.html"), "rb") as f:
                return self._send(200, f.read(), "text/html")
        if path == "/api/games":
            return self._send(200, self.launcher.view())
        if path == "/api/progress":
            return self._send(200, {"steps": list(self.launcher.steps)})
        self._send(404, {"error": "not found"})

    def do_POST(self):
        # another web site's page can't send this type without asking first, so it can't start anything here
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
        except (ValueError, KeyError, TypeError) as e:
            return self._send(400, {"ok": False, "log": [f"bad request: {e}"]})
        self._send(404, {"ok": False, "log": ["not found"]})

    def log_message(self, fmt, *args):
        pass
