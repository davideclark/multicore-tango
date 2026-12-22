"""python -m launcher.test_launcher    (no board needed)

A pretended Pico on this PC runs a machine, changes it as the real one does (drops every connection, is away for a moment) and
writes down what it is asked. Nothing that touches the card may reach it while an Acorn runs."""
import ftplib
import json
import shutil
import socket
import socketserver
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
from http.server import ThreadingHTTPServer
from unittest import mock

from . import __main__ as launcher, board, paths
from .amiga import ftp_put

SAFE = ("machine", "name", "version", "quiet", "wifi status")


class FakePico(socketserver.ThreadingTCPServer):
    allow_reuse_address = daemon_threads = True

    def __init__(self):
        super().__init__(("127.0.0.1", 0), Session)
        self.machine, self.host, self.away, self.log, self.bad, self.socks = "atom", "multicore-1", 0, [], [], set()
        self.dead = False
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def restart(self, machine):
        if not self.dead:
            self.machine = machine
        self.away = time.time() + 1.5
        for s in list(self.socks):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


class Session(socketserver.StreamRequestHandler):
    def handle(self):
        p = self.server
        if time.time() < p.away:
            return
        p.socks.add(self.connection)
        try:
            self.wfile.write(b"hello\r\n> ")
            for raw in self.rfile:
                line = raw.decode().strip()
                p.log.append((p.machine, line))
                if p.machine != "amiga" and line not in SAFE and not line.startswith("machine "):
                    p.bad.append(line)
                out, then = "OK", None
                if line == "machine":
                    out = f"running: {p.machine}\r\nsaved: {p.machine}\r\n0 steps"
                elif line.startswith("machine "):
                    out, then = "OK: switching", line.split()[1]
                elif line == "name":
                    out = f"name: Multicore-1\r\nhost: {p.host}"
                elif line == "version":
                    out = "firmware: test"
                elif line == "set":
                    out = "T=1 C=3 K=1 Y=1 X=1 Q=1 D=0 P=1 I=1"
                self.wfile.write(f"{line}\r\n{out}\r\n> ".encode())
                if then:
                    return p.restart(then)
        except OSError:
            pass
        finally:
            p.socks.discard(self.connection)


class NoFtp(ftplib.FTP):
    """No FTP server here: only which machine ran when a session was asked for."""
    fake, tried = None, []

    def connect(self, *a, **k):
        NoFtp.tried.append(self.fake.machine)
        raise ConnectionRefusedError("no FTP in this test")


class Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.fake = NoFtp.fake = FakePico()
        cls.patches = [mock.patch.object(ftplib, "FTP", NoFtp), mock.patch("launcher.amiga.cardlib.HERE", cls.dir),
                       mock.patch("launcher.amiga.sysdata.SYSTEMS", cls.dir + "/systems"), mock.patch.object(paths, "AMIGA_DATA", cls.dir)]
        for p in cls.patches:
            p.start()
        cls.pico = board.Pico("127.0.0.1", "multicore-1", cls.fake.server_address[1])
        launcher.make(cls.pico, settle_ms=0)
        cls.web = ThreadingHTTPServer(("127.0.0.1", 0), launcher.Handler)
        threading.Thread(target=cls.web.serve_forever, daemon=True).start()
        cls.url = f"http://127.0.0.1:{cls.web.server_address[1]}"

    @classmethod
    def tearDownClass(cls):
        cls.web.shutdown()
        for p in cls.patches:
            p.stop()
        shutil.rmtree(cls.dir)

    def setUp(self):
        self.fake.dead, self.fake.host = False, "multicore-1"
        self.be("atom")
        NoFtp.tried.clear()

    def be(self, machine):
        self.fake.restart(machine)
        self.fake.away = 0
        self.pico.close()
        self.pico.seen = (None, 0.0)
        self.fake.log.clear()
        self.fake.bad.clear()

    def tearDown(self):
        self.assertEqual(self.fake.bad, [], "reached the Pico while an Acorn ran")
        self.assertNotIn("atom", NoFtp.tried, "FTP while an Acorn ran")

    def get(self, path, raw=False):
        try:
            with urllib.request.urlopen(self.url + path, timeout=60) as r:
                data = r.read()
        except urllib.error.HTTPError as e:
            data = e.read()
        return data if raw else json.loads(data)

    def post(self, path, **body):
        r = urllib.request.Request(self.url + path, json.dumps(body).encode(), {"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(r, timeout=60) as f:
                return json.load(f)
        except urllib.error.HTTPError as e:
            return json.load(e)

    def game(self, want):
        for s in self.get("/amiga/api/sections")["sections"]:
            for t in s["titles"]:
                if s["id"] == "games" and want(t):
                    return t

    def test_first_page(self):
        self.assertIn(b"Multicore Launcher", self.get("/", raw=True))
        self.assertEqual(self.get("/api/board"), {"machine": "Atom"})
        self.assertIn(b"All systems", self.get("/amiga", raw=True))         # sent on to /amiga/

    def test_browsing_while_an_acorn_runs(self):
        t = self.game(lambda t: t.get("cover"))
        self.assertTrue(self.get("/amiga/" + t["cover"], raw=True)[:3] in (b"\xff\xd8\xff", b"\x89PN"))
        self.assertEqual(self.get("/amiga/api/state")["machine"], "Atom")
        for path in ("libgen", "favs", "disks", "pads", "machines", "wifi", "addjob"):
            self.get("/amiga/api/" + path)
        self.get("/amiga/lib/media/games/00/nothere.jpg", raw=True)
        launcher.amiga.Handler.launcher.card.checked = 0
        self.get("/amiga/api/libgen")

    def test_every_other_button_is_refused(self):
        t = self.game(lambda t: t.get("disks"))
        k = {"section": "games", "key": t["key"]}
        for path, body in (("reset", {}), ("eject", {"drive": 0}), ("insert", {**k, "disk": 0, "drive": 0}), ("protect", {"writable": True}),
                           ("mydisk", {"action": "new", "drive": 0, "name": "x"}), ("profile", {**k, "profile": None}), ("fav", {**k, "on": True}),
                           ("wifi", {"action": "connect", "ssid": "x"}), ("wifi/scan", {}), ("pads/scan", {}), ("titleplan", {**k, "plan": None}),
                           ("whdcheck", {}), ("titledrives", {**k, "drives": 2})):
            r = self.post("/amiga/api/" + path, **body)
            self.assertFalse(r["ok"], path)
            self.assertIn("Atom is running", " ".join(r["log"]), path)

    def test_play_switches(self):
        t = self.game(lambda t: t.get("disks") and "unsupported" not in t)
        r = self.post("/amiga/api/play", section="games", key=t["key"])
        self.assertTrue(r["ok"], r)
        self.assertEqual(self.fake.machine, "amiga")
        sent = [c for m, c in self.fake.log if m == "amiga" and c not in SAFE]
        self.assertEqual(sent[0], "set")
        self.assertEqual((sent[1], sent[-1]), ("reset hold", "reset release"))
        self.assertIn(f"mount 0 {t['disks'][0]['path']}", sent)

    def test_play_on_the_amiga_doesnt_switch(self):
        self.be("amiga")
        t = self.game(lambda t: t.get("disks") and "unsupported" not in t)
        self.assertTrue(self.post("/amiga/api/play", section="games", key=t["key"])["ok"])
        self.assertFalse([c for _, c in self.fake.log if c.startswith("machine ")])

    def test_whdload_writes_its_floppy_on_the_amiga_only(self):
        t = self.game(lambda t: t.get("whd"))
        r = self.post("/amiga/api/playwhd", section="games", key=t["key"], launch=0)
        self.assertFalse(r["ok"])                           # no FTP here
        self.assertIn("amiga", NoFtp.tried)
        self.assertEqual([c for _, c in self.fake.log if c.startswith("reset")][-1], "reset release")

    def test_unknown_title_doesnt_switch(self):
        self.assertFalse(self.post("/amiga/api/play", section="games", key="nothing")["ok"])
        self.assertEqual(self.fake.machine, "atom")

    def test_changed_from_the_menu(self):
        """The machine changes behind the launcher's back, with its session open."""
        self.be("amiga")
        self.pico.command("set")
        self.fake.restart("atom")
        self.fake.away = 0
        time.sleep(0.05)
        with self.assertRaises(board.AcornRuns):
            self.pico.command("eject 0")
        with self.assertRaises(board.AcornRuns):
            ftp_put.connect("127.0.0.1")

    def test_machine_that_doesnt_start(self):
        self.fake.dead = True
        t = self.game(lambda t: t.get("disks") and "unsupported" not in t)
        with mock.patch.object(board, "SWITCH_S", 4):
            r = self.post("/amiga/api/play", section="games", key=t["key"])
        self.assertFalse(r["ok"])
        self.assertIn("did not start", " ".join(r["log"]))

    def test_two_plays_and_a_page_during_the_switch(self):
        t = self.game(lambda t: t.get("disks") and "unsupported" not in t)
        out = []
        th = threading.Thread(target=lambda: out.append(self.post("/amiga/api/play", section="games", key=t["key"])))
        th.start()
        time.sleep(0.7)
        self.assertIn("busy", " ".join(self.post("/amiga/api/play", section="games", key=t["key"])["log"]))
        self.assertEqual(self.get("/api/board"), {"switching": True})
        th.join()
        self.assertTrue(out[0]["ok"])

    def test_another_board_answers(self):
        self.fake.host = "amiga-1"
        with self.assertRaises(board.WrongBoard):
            self.pico.command("name")
        self.assertFalse(self.post("/amiga/api/reset")["ok"])
        self.assertEqual({c for _, c in self.fake.log}, {"quiet", "name"})

    def test_pictures_only(self):
        for path in ("/amiga/media/../server.py", "/amiga/media/%2e%2e/workbench.json", "/amiga/lib/media/../version.txt"):
            self.assertIn(b"not found", self.get(path, raw=True))


if __name__ == "__main__":
    unittest.main(warnings="ignore")
