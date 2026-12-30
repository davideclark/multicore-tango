"""python -m launcher.test_launcher    (no board needed)

A pretended Pico on this PC runs a machine, changes it as the real one does (drops every connection, is away for a moment) and
writes down what it is asked. Nothing that touches the card may reach it while an Acorn runs."""
import concurrent.futures
import io
import hashlib
import base64
import ftplib
import json
import os
import re
import shutil
import socket
import socketserver
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from http.server import ThreadingHTTPServer
from unittest import mock

from PIL import Image

from . import __main__ as launcher, board, paths
from .acorn import cardlist as acorn_cardlist
from .c64 import addgame, gamepics, server as c64_server
from .amiga import addtitle, cardlib, librecord, pictures
from .acorn import pico as acorn_pico, server as acorn_server
from .amiga import ftp_put

C64_ONLY = ("mount 0 C64/", "mount 1 C64/", "mount 2 C64/", "eject 1", "eject 0", "drives", "ls /C64", "ls /Launcher/c64/", "key ")      # what may reach a running C64
C64_CARD = {"Both.d64": b"b", "Both.crt": b"c", "Other.D64": b"o", "Tool.prg": b"t", "notes.txt": b"n"}
SAFE = ("machine", "name", "version", "quiet", "wifi status", "update")


class FakePico(socketserver.ThreadingTCPServer):
    allow_reuse_address = daemon_threads = True

    def __init__(self):
        super().__init__(("127.0.0.1", 0), Session)
        self.machine, self.host, self.away, self.log, self.bad, self.socks = "atom", "multicore-1", 0, [], [], set()
        self.dead, self.links, self.stick = False, [], True
        self.c64, self.pics, self.originals = dict(C64_CARD), {}, {}
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def restart(self, machine):
        if not self.dead:
            self.machine = machine
        self.away = time.time() + 1.5
        for c in self.links:
            c.is_connected = False
        self.links.clear()
        for s in list(self.socks):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


    def answer(self, line, forbidden):
        """forbidden: only harmless questions may come this way now."""
        self.log.append((self.machine, line))
        if forbidden and line not in SAFE and not line.startswith(("machine ", "update start ")):
            if self.machine != "c64" or not line.startswith(C64_ONLY):
                self.bad.append(line)
        if line == "ls /C64":
            return "".join(n + "\r\n" for n in self.c64) + f"sub/\r\nOK {len(self.c64) + 1}", None
        if line == "ls /Launcher/c64/pictures":
            return "".join(n + "\r\n" for n in self.pics) + f"OK {len(self.pics)}", None
        if line == "ls /Launcher/c64/originals":
            return "".join(n + "\r\n" for n in self.originals) + f"OK {len(self.originals)}", None
        if line == "drives":
            return "0: C64/Other.D64\r\n1: -\r\nOK", None
        if line == "machine":
            return f"running: {self.machine}\r\nsaved: {self.machine}\r\n0 steps", None
        if line.startswith("machine "):
            return "OK: switching", line.split()[1]
        if line == "update":
            return "installed 1\r\nrelease 2\r\ntext All of it\r\npart beeb 907418\r\npart atom 907418" if self.stick else "installed 1\r\nERROR: no stick", None
        if line.startswith("update start "):
            return ("OK: installing release 2", self.machine) if self.stick and line.endswith(" 2") else ("ERROR: the stick has release 2", None)
        return {"name": f"name: Multicore-1\r\nhost: {self.host}", "version": "firmware: test",
                "set": "T=1 C=3 K=1 Y=1 X=1 Q=1 D=0 P=1 I=1"}.get(line, "OK"), None


class FakeBluetooth(acorn_pico.Pico):
    """The Acorn side's link: no radio, the same pretended Pico. A restart of it ends the connection."""
    fake = None

    async def _open(self, find):
        if time.time() < self.fake.away:
            raise acorn_pico.PicoError("not found over Bluetooth")
        self.here, self.client, self.buf = None, mock.Mock(is_connected=True), bytearray()
        self.fake.links.append(self.client)

    async def _close(self):
        self.client = None

    async def _ask(self, line):
        if not self.connected():
            raise acorn_pico.PicoError("the Pico dropped the connection")
        out, then = self.fake.answer(line, self.fake.machine == "amiga")
        if then:
            leaving = self.fake.machine
            self.fake.restart(then)
            if leaving == "amiga":          # as the real one: the answer never gets out, and the link isn't seen to drop
                raise acorn_pico.PicoError("the Pico did not answer")
        return out

    async def _ask_all(self, lines):
        return [await self._ask(c) for c in lines]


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
                out, then = p.answer(line, p.machine not in board.AMIGAS)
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


class CardFtp:
    """The card's C64 folder, by the Pico's rules. drop: how many of the next copies end early; flip: arrive changed."""
    drop = flip = 0

    def __init__(self, fake):
        self.fake = fake
        assert fake.machine in ("c64", "amiga"), "FTP while an Acorn ran"

    def close(self):
        pass

    def mkd(self, path):
        raise ftplib.error_perm("550 there")

    def at(self, path):
        folder, _, name = path.rpartition("/")
        return {"C64": self.fake.c64, "Launcher/c64/pictures": self.fake.pics, "Launcher/c64/originals": self.fake.originals}[folder], name

    def storbinary(self, cmd, src):
        data = src.read()
        files, name = self.at(cmd[len("STOR "):])
        files[name] = data[:-1] + b"?" if CardFtp.flip else data[:9] if CardFtp.drop else data
        CardFtp.flip = max(0, CardFtp.flip - 1)
        if CardFtp.drop:
            CardFtp.drop -= 1
            raise ConnectionResetError("dropped")

    def retrbinary(self, cmd, take):
        files, name = self.at(cmd[len("RETR "):])
        take(files[name])

    def size(self, path):
        files, name = self.at(path)
        return len(files[name])

    def rename(self, a, b):
        (old, a), (new, b) = self.at(a), self.at(b)
        if b.lower() in [n.lower() for n in new]:
            raise ftplib.error_perm("550 Rename failed.")
        new[b] = old.pop(a)

    def delete(self, path):
        files, name = self.at(path)
        del files[name]


def crt(kind=0):
    return b"C64 CARTRIDGE   " + bytes([0, 0, 0, 0x40, 1, 0]) + kind.to_bytes(2, "big") + bytes(40) + b"CHIP" + bytes(8300)


class PictureTests(unittest.TestCase):
    """The fetcher alone, against an FTP server that drops, cuts and refuses."""
    JPG = b"\xff\xd8" + bytes(500) + b"\xff\xd9"

    def setUp(self):
        self.open = self.most = self.reads = self.sessions = 0
        self.got, self.allowed, self.job = {}, True, threading.Lock()
        self.p = pictures.Pictures(self.connect, self.read, self.got.__setitem__, self.job.locked)
        for name, v in (("REST", 0.2), ("FORGET", 3), ("IDLE", 0.3)):
            patch = mock.patch.object(pictures, name, v)
            patch.start()
            self.addCleanup(patch.stop)

    def connect(self):
        if not self.allowed:
            raise board.AcornRuns("an Acorn runs")
        self.sessions += 1
        self.open += 1
        self.most = max(self.most, self.open)
        s = mock.Mock(sock=None)
        s.close = lambda: setattr(self, "open", self.open - 1)
        return s

    def read(self, ftp, rel):
        self.reads += 1
        time.sleep(0.005)
        if "none" in rel:
            raise ftplib.error_perm("550 no such file")
        if self.reads % 10 == 3:
            raise ConnectionResetError("dropped")
        return self.JPG[:200] if self.reads % 10 == 7 else self.JPG

    def ask(self, rel, seconds=8):
        end = time.time() + seconds
        while time.time() < end:
            try:
                return self.p.get(rel)
            except pictures.Pending:
                time.sleep(0.05)
        return "pending"

    def test_a_page_full_over_one_connection(self):
        names = [f"media/{i}.jpg" for i in range(60)]
        with concurrent.futures.ThreadPoolExecutor(20) as x:
            self.assertEqual(list(x.map(self.ask, names)), [True] * 60)
        self.assertEqual(self.got, dict.fromkeys(names, self.JPG))          # none cut short
        self.assertEqual(self.most, 1)
        self.assertGreater(self.sessions, 1)                                # it did get dropped
        time.sleep(1)
        self.assertEqual(self.open, 0)                                      # given back

    def test_missing_is_asked_once(self):
        self.assertIs(self.ask("media/none.jpg"), False)
        n = self.reads
        self.assertIs(self.ask("media/none.jpg"), False)
        self.assertEqual(self.reads, n)

    def test_waits_for_the_amiga_and_for_play(self):
        self.allowed = False
        self.assertEqual(self.ask("media/1.jpg", 1), "pending")
        self.assertEqual(self.sessions, 0)
        self.allowed = True
        with self.job:
            time.sleep(0.4)
            self.assertEqual(self.ask("media/1.jpg", 1), "pending")
        self.assertIs(self.ask("media/1.jpg"), True)


class FakeCard:
    """The card's title list and files in memory, with the Pico's rule: a change needs the rev it was read at."""
    _mkdirs = staticmethod(lambda ftp, path: None)

    def __init__(self):
        self.files, self.recs, self.version = {}, {}, 1

    def check(self, every=0):
        return True

    def titles(self):
        return {(s, r["key"] if "key" in r else f"{r['folder']}/{r['title']}"):
                {**r, "key": r.get("key") or f"{r['folder']}/{r['title']}", "lib_rev": rev, "lib_letter": r["folder"]}
                for (s, e), (rev, r) in self.recs.items()}

    def record_for(self, t):
        rev, rec = self.recs[t["section"], t["entry"]]
        return rec["folder"], rev, json.loads(json.dumps(rec))

    def newentry(self, section):
        return 900

    def put(self, rec, letter, rev, files, say):
        k = rec["section"], rec["entry"]
        if self.recs.get(k, (0,))[0] != rev:
            raise cardlib.Changed("changed")
        self.files.update({f"{cardlib.REMOTE}/{librecord.media_dir(*k)}/{n}": d for n, d in files.items()})
        self.version += 1
        self.recs[k] = self.version, json.loads(json.dumps(rec))
        return self.version

    def remove(self, t):
        del self.recs[t["section"], t["entry"]]
        return self.version

    def delete_media(self, section, entry, names):
        for n in names:
            self.files.pop(f"{cardlib.REMOTE}/{librecord.media_dir(section, entry)}/{n}", None)

    def _get(self, ftp, path):
        if path not in self.files:
            raise ftplib.error_perm("550 not found")
        return self.files[path]


class AddTests(unittest.TestCase):
    ADF = b"DOS\0" + bytes(901116)

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir)
        c = self.card = FakeCard()
        self.drives, self.acorn = [], False

        def amiga():
            if self.acorn:
                raise board.AcornRuns("the Atom is running")
        l = self.l = mock.Mock(card=c, titles={})
        l.pico.job = threading.Lock()
        l.pico.require_amiga = amiga
        l.pico.command = lambda x: self.drives
        l.reload_catalog = lambda: setattr(l, "titles", c.titles())
        ftp = mock.Mock()

        def there(path):
            if path not in c.files:
                raise ftplib.error_perm("550 File not found")
            return len(c.files[path])

        def gone(path):
            there(path)
            del c.files[path]
        ftp.size, ftp.delete = there, gone

        def put(host, local, remote, tries, progress):
            with open(local, "rb") as f:
                c.files[remote] = f.read()
        for target, name, v in ((addtitle.ftp_put, "connect", lambda host: ftp), (addtitle.ftp_put, "put", put),
                                (addtitle.ftp_put, "remote_sha256", lambda h, r, n, t, p: hashlib.sha256(c.files[r]).hexdigest()),
                                (addtitle.sysdata, "folder", self.dir), (addtitle.cardlib.CardLib, "_mkdirs", c._mkdirs)):
            p = mock.patch.object(target, name, v)
            p.start()
            self.addCleanup(p.stop)
        self.a = addtitle.Adder(l)

    def do(self, what, **req):
        getattr(self.a, what)(req)
        with self.l.pico.job:               # the job has let go of the board
            return self.a.job

    @staticmethod
    def png(colour):
        out = io.BytesIO()
        Image.new("RGB", (64, 80), colour).save(out, "PNG")
        return {"name": "x.png", "data": base64.b64encode(out.getvalue()).decode()}

    def add(self, n=1, title="Test One", **more):
        d = [{"name": f"{i}.adf", "data": base64.b64encode(self.ADF).decode()} for i in range(n)]
        return self.do("start", section="games", title=title, disks=d, **more)

    def test_add_edit_revert_remove(self):
        j = self.add(2, cover=self.png("red"), year="1990", disk_names=["Boot", ""])
        self.assertEqual(j.state, "done", j.log)
        t = self.l.titles["games", "T/Test One"]
        self.assertEqual([(d["label"], d["path"]) for d in t["disks"]],
                         [("Boot", "Games/T/Test One_Disk1.adf"), ("2", "Games/T/Test One_Disk2.adf")])
        before = dict(self.card.files)
        form = dict(edit=True, section="games", key=t["key"], title=t["title"], lib_rev=t["lib_rev"], year="1991")
        j = self.do("start", **form, cover=self.png("blue"), shot=self.png("green"))
        self.assertEqual(j.state, "done", j.log)
        t = self.l.titles["games", "T/Test One"]
        self.assertEqual((t["year"], len(t["disks"]), t["disks"][0]["label"]), ("1991", 2, "Boot"))
        self.assertEqual(set(t["media"]) & {"cover", "shot"}, {"cover", "shot"})
        self.assertEqual(self.do("start", **form).state, "failed")          # the form's rev is old now
        self.assertTrue(self.a.can_revert("games", 900))
        j = self.do("revert", section="games", key=t["key"], lib_rev=t["lib_rev"])
        self.assertEqual(j.state, "done", j.log)
        self.assertEqual(self.card.files, before)
        t = self.l.titles["games", "T/Test One"]
        self.assertEqual((t["year"], "shot" in t["media"], self.a.can_revert("games", 900)), ("1991", False, False))
        j = self.do("start", edit=True, section="games", key=t["key"], title=t["title"], lib_rev=t["lib_rev"],
                    disks=[{"name": "a.adf", "data": base64.b64encode(self.ADF).decode()}])
        self.assertEqual(j.state, "done", j.log)
        self.assertEqual([p for p in self.card.files if p.startswith("/Games")], ["/Games/T/Test One.adf"])
        t = self.l.titles["games", "T/Test One"]
        self.drives = ["0: Games/T/Test One.adf"]
        self.assertEqual(self.do("remove", section="games", key=t["key"], lib_rev=t["lib_rev"]).state, "failed")
        self.assertIn(("games", 900), self.card.recs)
        self.drives = []
        self.assertEqual(self.do("remove", section="games", key=t["key"], lib_rev=t["lib_rev"]).state, "done")
        self.assertEqual((self.card.recs, [p for p in self.card.files if p.startswith("/Games")]), ({}, []))

    def test_refused_before_anything_is_touched(self):
        self.add()
        files, recs = dict(self.card.files), dict(self.card.recs)
        self.card.files["/Games/O/Other.adf"] = files["/Games/O/Other.adf"] = b"another title's"
        for j in (self.add(), self.add(title="Other"), self.add(title="a/b"), self.add(title="Bad", cover={"name": "x.png", "data": "AAAA"}),
                  self.do("start", section="games", title="No disks"), self.add(title="Small", workbench="none"),
                  self.do("start", section="workbench", title="x"), self.do("remove", section="games", key="N/None")):
            self.assertEqual(j.state, "failed", j.log)
        self.acorn = True
        self.assertIn("Atom is running", self.add(title="New").log[-1])
        self.assertEqual((self.card.files, self.card.recs), (files, recs))

    def test_a_shared_disk_stays(self):
        self.add()
        rev, rec = self.card.recs["games", 900]
        self.card.recs["games", 901] = 1, {**rec, "title": "Twin", "entry": 901}
        self.assertEqual(self.do("remove", section="games", key="T/Test One", lib_rev=rev).state, "done")
        self.assertIn("/Games/T/Test One.adf", self.card.files)


class Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp()
        cls.fake = NoFtp.fake = FakeBluetooth.fake = FakePico()
        cls.patches = [mock.patch.object(ftplib, "FTP", NoFtp), mock.patch("launcher.amiga.cardlib.HERE", cls.dir),
                       mock.patch("launcher.amiga.sysdata.SYSTEMS", cls.dir + "/systems"), mock.patch.object(paths, "AMIGA_DATA", cls.dir),
                       mock.patch.object(paths, "ACORN_DATA", cls.dir + "/acorn"), mock.patch.object(acorn_pico, "Pico", FakeBluetooth),
                       mock.patch.object(paths, "C64_DATA", cls.dir + "/c64"), mock.patch.object(c64_server, "BOOT_S", 0), mock.patch.object(c64_server, "HOLD_S", 0),
                       mock.patch.object(c64_server, "GAP_S", 0), mock.patch.object(acorn_server.Launcher, "wait_for", lambda self, m, what: 0),
                       mock.patch.object(acorn_server, "DIN_WAIT", 0), mock.patch.object(acorn_server, "FULL_RESET_WAIT", 0)]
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

    # ---- the C64
    def sent(self, *machines):
        return [c for m, c in self.fake.log if m in (machines or ("c64",)) and c not in SAFE]

    def test_c64_list(self):
        self.be("c64")
        r = self.get("/c64/api/games")
        self.assertEqual((r["machine"], r["error"]), ("Commodore 64", ""))
        self.assertEqual([(g["title"], [f["file"] for f in g["files"]]) for g in r["games"]],
                         [("Both", ["Both.crt", "Both.d64"]), ("Other", ["Other.D64"]), ("Tool", ["Tool.prg"])])
        self.assertEqual(self.get("/api/board"), {"machine": "Commodore 64"})
        self.be("atom")                                 # the list stays, and the card isn't touched (tearDown looks)
        self.assertEqual(len(self.get("/c64/api/games")["games"]), 3)
        self.assertEqual(self.sent("atom"), [])
        self.be("amiga")
        self.assertEqual(len(self.get("/c64/api/games")["games"]), 3)

    def test_c64_play(self):
        self.be("c64")
        self.get("/c64/api/games")
        for start in ("atom", "amiga", "c64"):
            for file in ("Both.crt", "Other.D64", "Tool.prg"):
                self.be(start)
                r = self.post("/c64/api/play", file=file)
                self.assertTrue(r["ok"], r)
                self.assertEqual(self.fake.machine, "c64")
                sent = self.sent()
                keys = [c for c in sent if c.startswith("key ")]
                if file == "Both.crt":
                    self.assertEqual(sent, ["mount 1 C64/Both.crt"])
                elif file == "Tool.prg":
                    self.assertEqual(sent, ["eject 1", "mount 2 C64/Tool.prg"])
                else:
                    self.assertEqual(sent[:2], ["mount 0 C64/Other.D64", "eject 1"])
                    self.assertEqual(keys, sent[2:])
                    self.assertEqual(keys[-3:], ["key 28 down", "key 28 up", "key release"])
                    self.assertEqual(sum(c.endswith("down") for c in keys), sum(c.endswith("up") for c in keys))

    def test_c64_refuses(self):
        self.be("c64")
        for file in ("notes.txt", "../BEEB.MMB", "nothere.crt", 5):
            self.assertIn("bad request", self.post("/c64/api/play", file=file)["log"][0])
        self.assertEqual(self.sent(), [])
        self.be("atom")
        self.assertIn("this needs the Commodore 64", self.post("/c64/api/restart")["log"][0])
        self.assertEqual(self.sent("atom"), [])

    def c64_card(self):
        self.fake.c64 = dict(C64_CARD)
        CardFtp.drop = CardFtp.flip = 0
        self.addCleanup(self.fake.__setattr__, "c64", dict(C64_CARD))
        side = launcher.c64.Handler.launcher
        for p in (mock.patch.object(side.card, "connect", self.c64_connect), mock.patch.object(side.pic_card, "connect", self.c64_connect), mock.patch.object(side.first_card, "connect", self.c64_connect), mock.patch.object(addgame, "WAIT_S", 0)):
            p.start()
            self.addCleanup(p.stop)

    def c64_connect(self):
        self.pico.require(c64_server.CARD_OK)
        return CardFtp(self.fake)

    def look(self, name, data, kind="application/octet-stream"):
        r = urllib.request.Request(self.url + "/c64/api/look?name=" + urllib.parse.quote(name), data, {"Content-Type": kind})
        try:
            with urllib.request.urlopen(r, timeout=60) as f:
                return json.loads(f.read())
        except urllib.error.HTTPError as e:
            return json.loads(e.read())

    def zip(self, **files):
        b = io.BytesIO()
        with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
            for n, d in files.items():
                z.writestr(n.replace("__", "."), d)
        return b.getvalue()

    def test_c64_add(self):
        self.c64_card()
        disk = bytes(range(256)) * 683
        for start in ("c64", "amiga", "atom"):
            self.fake.c64 = dict(C64_CARD)
            if start == "atom":
                self.get("/c64/api/games")              # (the list it remembers)
            self.be(start)
            r = self.look("ouch.zip", self.zip(ouch_run_v1__crt=crt(), ouch_run_v1__d64=disk, readme__txt=b"x", bad__crt=crt(77)))
            self.assertEqual([(f["title"], f["ext"], f["problem"][:19]) for f in r["files"]],
                             [("Ouch Run V1", "crt", ""), ("Ouch Run V1", "d64", ""), ("Bad", "crt", "a cartridge of type")])
            CardFtp.drop, CardFtp.flip = 1, 1               # a dropped line and a wrong byte: both noticed
            got = self.post("/c64/api/add", turn=r["turn"], files=[{"file": 0, "title": "Ouch!  Run"}, {"file": 1, "title": "Ouch! Run"}])
            self.assertTrue(got["ok"], got)
            self.assertEqual(self.fake.machine, "amiga" if start == "amiga" else "c64")
            self.assertEqual(self.sent("atom"), ["machine c64"] if start == "atom" else [])
            self.assertEqual((CardFtp.drop, CardFtp.flip), (0, 0))
            self.assertEqual(self.fake.c64, {**C64_CARD, "Ouch! Run.crt": crt(), "Ouch! Run.d64": disk})
            self.assertIn("Ouch! Run", [g["title"] for g in self.get("/c64/api/games")["games"]])

    def test_c64_cartridge_types(self):
        core = os.path.join(os.path.dirname(paths.REPO), "C64Nano", "src", "cartridge.sv")
        if not os.path.exists(core):
            self.skipTest("the C64 core's source isn't on this PC")
        with open(core, encoding="utf-8", errors="replace") as f:
            src = re.sub(r"//[^\n]*", "", f.read())
        src = src[src.index("case(cart_id)"):]
        labels = re.findall(r"(?m)^\t\t((?:\d+\s*,\s*)*\d+)\s*:", src[:src.index("endcase", src.index("99:"))])
        self.assertEqual({int(n) for l in labels for n in re.findall(r"\d+", l)}, addgame.CARTRIDGES)

    def test_c64_add_refuses(self):
        self.c64_card()
        self.be("c64")
        for name, data in (("a.txt", b"x"), ("a.zip", b"PK not"), ("a.zip", self.zip(a__txt=b"x"))):
            self.assertFalse(self.look(name, data)["ok"], name)
        self.assertEqual(self.look("a.crt", crt(), "text/plain")["log"], ["JSON only"])
        self.assertTrue(all(self.look(n, b"x" * 999)["files"][0]["problem"] for n in ("a.crt", "a.d64", "a.g64")))
        old = self.look("new.prg", b"x" * 99)
        turn = self.look("../../new.prg", b"x" * 99)["turn"]
        for t, i, title in ((old["turn"], 0, "New"), (turn, 0, "TOOL"), (turn, 0, "../x"), (turn, 0, ""), (turn, 0, "con"), (turn, 0, "a."), (turn, 5, "New"), (turn, "0", "New")):
            self.assertFalse(self.post("/c64/api/add", turn=t, files=[{"file": i, "title": title}])["ok"], title)
        self.assertFalse(self.post("/c64/api/add", turn=turn, files=[])["ok"])
        CardFtp.flip = 9
        self.assertIn("doesn't read back right", self.post("/c64/api/add", turn=turn, files=[{"file": 0, "title": "New"}])["log"][-1])
        self.assertEqual({n: d for n, d in self.fake.c64.items() if n != addgame.PART}, C64_CARD)
        self.be("atom")                                 # a name that is taken: no change of machine for it
        self.assertIn("already", self.post("/c64/api/add", turn=turn, files=[{"file": 0, "title": "tool"}])["log"][-1])
        self.assertEqual(self.fake.machine, "atom")

    def test_c64_pictures(self):
        self.c64_card()
        self.be("c64")
        def games():
            return {g["title"]: g["picture"] for g in self.get("/c64/api/games")["games"]}
        self.assertEqual(set(games().values()), {""})
        def picture(size, kind="PNG", mode="RGB"):
            b = io.BytesIO()
            Image.new(mode, size, 5).save(b, kind)
            return b.getvalue()
        def send(title, data, kind="application/octet-stream"):
            r = urllib.request.Request(self.url + "/c64/api/picture?title=" + urllib.parse.quote(title), data, {"Content-Type": kind})
            try:
                with urllib.request.urlopen(r, timeout=60) as f:
                    return json.loads(f.read())["ok"]
            except urllib.error.HTTPError as e:
                return json.loads(e.read())["ok"]
        for data, size in ((picture((320, 200), "GIF", "P"), (320, 200)), (picture((3000, 1500), "JPEG"), (960, 480))):
            self.assertTrue(send("Tool", data))
            self.assertTrue(games()["Tool"])
            with Image.open(io.BytesIO(self.get("/c64/api/picture?title=Tool", raw=True))) as im:
                self.assertEqual((im.format, im.size), ("WEBP", size))
        before = self.get("/c64/api/picture?title=Tool", raw=True)
        for title, data in (("Tool", b"<svg onload=x>"), ("Tool", data[:50]), ("../Tool", data), ("Nothere", data)):
            self.assertFalse(send(title, data), title)
        self.assertFalse(send("Tool", data, "text/plain"))
        self.assertEqual(self.get("/c64/api/picture?title=Tool", raw=True), before)
        self.assertIn("error", self.get("/c64/api/picture?title=..%2F..%2Ffiles"))
        self.assertEqual(gamepics.key("../A:b\\c%"), "..%2Fa%3Ab%5Cc%25")
        self.assertEqual([(n[:5], n[-5:]) for n in self.fake.pics], [("tool.", ".webp")])      # the picture before it is gone
        shutil.rmtree(os.path.join(paths.C64_DATA, "card-pictures"))                        # from the card again
        self.assertEqual(self.get("/c64/api/picture?title=Tool", raw=True), before)
        def view():
            return next(g for g in self.get("/c64/api/games")["games"] if g["title"] == "Tool")
        first, now = list(self.fake.originals), list(self.fake.pics)
        self.assertTrue(len(first) == len(now) == 1 and first != now and view()["original"])
        self.assertTrue(send("Tool", picture((50, 50))))                                    # a third one: the first stays
        self.assertEqual(list(self.fake.originals), first)
        self.assertTrue(self.post("/c64/api/picture/original", title="Tool")["ok"])
        self.assertEqual((list(self.fake.pics), self.fake.originals, view()["original"]), (first, {}, False))
        self.assertFalse(self.post("/c64/api/picture/original", title="Tool")["ok"])
        self.assertTrue(send("Tool", data))
        self.fake.pics["other.00000001.webp"] = before      # by another launcher
        self.assertEqual(games()["Other"], "00000001")
        self.be("atom")                                     # the picture it has stays; nothing goes to the card
        self.assertEqual(self.get("/c64/api/picture?title=Tool", raw=True), before)
        self.assertFalse(send("Tool", data))
        self.assertIn("Atom is running", self.post("/c64/api/picture/remove", title="Tool")["log"][0])
        self.be("c64")
        self.assertTrue(self.post("/c64/api/picture/remove", title="Tool")["ok"])
        self.assertEqual(games()["Tool"], "")
        self.assertEqual(list(self.fake.pics), ["other.00000001.webp"])
        self.assertTrue(self.post("/c64/api/picture/original", title="Tool")["ok"])        # also after Remove
        self.assertEqual(sorted(self.fake.pics), ["other.00000001.webp"] + first)
        self.fake.pics.clear()

    def test_c64_remove(self):
        self.c64_card()
        self.be("c64")
        self.get("/c64/api/games")
        self.assertIn("bad request", self.post("/c64/api/remove", title="notes")["log"][0])
        for title, start in (("Both", "c64"), ("Other", "atom")):
            self.be(start) if start == "atom" else None
            r = self.post("/c64/api/remove", title=title)
            self.assertTrue(r["ok"], r)
        self.assertEqual(sorted(self.fake.c64), ["Tool.prg", "notes.txt"])
        self.assertEqual([c for c in self.sent() if c.startswith("eject")], ["eject 0"])       # only the one in the drive
        for n in ("Both.crt", "Both.d64", "Other.D64"):
            with open(f"{self.dir}/c64/removed/{n}", "rb") as f:
                self.assertEqual(f.read(), C64_CARD[n])

    def test_the_others_leave_the_c64_alone(self):
        self.be("c64")
        for path, body in (("reset", {}), ("eject", {"drive": 0}), ("wifi/scan", {})):
            self.assertIn("Commodore 64 is running", " ".join(self.post("/amiga/api/" + path, **body)["log"]), path)
        self.get("/amiga/lib/media/games/00/nothere.jpg", raw=True)
        t = self.acorn("beeb", "Zalaga")
        for path, body in (("reset", {"how": "break"}), ("reset", {"how": "ctrl"}), ("controls/send", {"id": t["id"]})):
            self.assertIn("Commodore 64 is running", " ".join(self.post("/acorn/api/" + path, **body)["log"]), path)
        self.assertEqual((self.sent(), NoFtp.tried), ([], []))

    def test_first_page(self):
        self.assertIn(b"Multicore Launcher", self.get("/", raw=True))
        self.assertEqual(self.get("/api/board"), {"machine": "Atom"})
        for s in self.get("/api/systems")["systems"]:
            self.assertIn(b"<svg", self.get(s["logo"], raw=True))
        self.assertIn(b"All systems", self.get("/amiga", raw=True))         # sent on to /amiga/

    def update(self, release):
        r = self.post("/api/update", release=release)
        end = time.time() + 20
        while r.get("state") == "running" and time.time() < end:
            time.sleep(0.1)
            r = self.get("/api/update/state")
        return r

    def test_update(self):
        with mock.patch.object(board, "UPDATE_AWAY_S", 0.3), mock.patch.object(board, "UPDATE_S", 3):
            for m, name in (("atom", "Atom"), ("amiga", "Amiga")):
                self.be(m)
                r = self.get("/api/update")
                self.assertEqual((r["release"], r["installed"], r["text"], r["parts"]), (2, 1, "All of it", ["beeb", "atom"]))
                self.assertEqual(self.update(2), {"state": "done", "release": 2, "machine": name})
            r = self.update(3)
            self.assertEqual((r["state"], r["error"]), ("failed", "the stick has release 2"))
            self.fake.stick = False
            try:
                self.assertEqual(self.get("/api/update"), {"installed": 1})
            finally:
                self.fake.stick = True
            with mock.patch.object(self.fake, "restart", lambda m: (type(self.fake).restart(self.fake, m), setattr(self.fake, "away", time.time() + 60))):
                self.assertIn("screen", self.update(2)["error"])        # it stays in the rescue core
            self.fake.away = 0

    def test_update_refused(self):
        self.assertIn("error", self.post("/api/update", release="x"))
        self.assertIn("error", self.post("/api/update"))
        q = urllib.request.Request(self.url + "/api/update", b'{"release": 2}', {"Content-Type": "text/plain"})
        with self.assertRaises(urllib.error.HTTPError):
            urllib.request.urlopen(q, timeout=5)
        with self.pico.job:
            self.assertIn("busy", self.post("/api/update", release=2)["error"])
        self.assertFalse([l for m, l in self.fake.log if l.startswith("update start")])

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

    def test_exact_68000(self):
        """A machine on the Amiga 500 core: made, kept, refused for what needs a 68020, and Play goes to that core."""
        l = launcher.amiga.Handler.launcher
        saved, before = [], l.card.system()
        def put(s, say=None):
            saved.append(s)
        t = self.game(lambda t: t.get("disks") and "unsupported" not in t and not t.get("options"))
        x = "A500 exact 68000"
        with mock.patch.object(l.card, "put_system", put), mock.patch.object(l, "reload_catalog"), mock.patch.object(l, "core_menu", lambda: None):
            self.assertTrue(l.machine_edit("add", x, copy_of="A500", core="a500")["ok"])
            new = saved[-1]
            self.assertEqual((new["cores"], new["machines"][x]), ({x: "a500"}, before["machines"]["A500"]))
            self.assertEqual({k: v for k, v in new.items() if k not in ("cores", "machines", "profiles")},
                             {k: v for k, v in before.items() if k not in ("cores", "machines", "profiles")})
            with self.assertRaisesRegex(ValueError, "68020"):
                l.machine_edit("set", "A1200", core="a500")
            with mock.patch.object(l.card, "system", lambda: new):
                l.machine_edit("set", x, {"D": 1})
                self.assertEqual(saved[-1]["cores"], {x: "a500"})
                l.machine_edit("set", x, core="amiga")
                self.assertNotIn("cores", saved[-1])
                l.machine_edit("remove", x)
                self.assertNotIn("cores", saved[-1])
        with mock.patch.dict(l.machines, new["machines"]), mock.patch.object(l, "cores", {x: "a500", "A1200": "a500"}):
            with mock.patch.dict(l.overrides, {t["key"]: x}):
                r = self.post("/amiga/api/play", section="games", key=t["key"])
                self.assertTrue(r["ok"], r)
                self.assertEqual(self.fake.machine, "a500")
                self.assertIn(f"mount 0 {t['disks'][0]['path']}", [c for m, c in self.fake.log if m == "a500"])
                self.assertIn("options", self.get("/amiga/api/state"))        # not "another machine runs"
                self.assertIn("this needs the Amiga", self.get("/amiga/api/machines")["error"])
                self.assertTrue(self.post("/amiga/api/reset")["ok"])
            with mock.patch.dict(l.overrides, {t["key"]: "A1200"}):       # named there by mistake: still the normal core
                self.assertTrue(self.post("/amiga/api/play", section="games", key=t["key"])["ok"])
                self.assertEqual(self.fake.machine, "amiga")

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

    # ---- the Acorn side
    def acorn(self, section, title):
        return next(t for s in self.get("/acorn/api/sections")["sections"] if s["id"] == section for t in s["titles"] if t["title"] == title)

    def test_acorn_play_switches_from_the_amiga(self):
        self.be("amiga")
        r = self.post("/acorn/api/play", id=self.acorn("beeb", "Zalaga")["id"])
        self.assertTrue(r["ok"], r)
        self.assertEqual(self.fake.machine, "beeb")
        self.assertGreater(sum(c.startswith("key ") for m, c in self.fake.log if m == "beeb"), 20)
        self.assertNotIn(("beeb", "reset"), self.fake.log)               # just loaded: its ROMs are fresh
        self.assertTrue(self.post("/acorn/api/play", id=self.acorn("beeb", "Zalaga")["id"])["ok"])
        self.assertIn(("beeb", "reset"), self.fake.log)                  # a second game: afresh

    def test_acorn_play_between_acorns(self):
        r = self.post("/acorn/api/play", id=self.acorn("electron", "Chuckie Egg")["id"])
        self.assertTrue(r["ok"], r)
        self.assertEqual(self.fake.machine, "electron")

    def test_atom_title_on_the_atom_doesnt_switch(self):
        t = next(t for s in self.get("/acorn/api/sections")["sections"] if s["id"] == "atom" for t in s["titles"] if "galaxian" in t["title"].lower())
        self.assertTrue(self.post("/acorn/api/play", id=t["id"])["ok"])
        self.assertFalse([c for _, c in self.fake.log if c.startswith("machine ")])
        self.assertTrue([c for _, c in self.fake.log if c.startswith("key ")])

    def test_no_keys_into_the_amiga(self):
        self.be("amiga")
        t = self.acorn("beeb", "Zalaga")
        for path, body in (("reset", {"how": "break"}), ("reset", {"how": "ctrl"}), ("controls/send", {"id": t["id"]})):
            r = self.post("/acorn/api/" + path, **body)
            self.assertFalse(r["ok"], path)
            self.assertIn("Amiga is running", " ".join(r["log"]))

    def test_acorn_pages(self):
        t = next(t for s in self.get("/acorn/api/sections")["sections"] for t in s["titles"] if t["pic"])
        self.assertEqual(self.get(t["pic"], raw=True)[:4], b"RIFF")
        self.assertEqual(self.get("/acorn/api/title?id=" + urllib.parse.quote(t["id"]))["id"], t["id"])
        self.assertEqual(self.get("/acorn/api/state")["machine"], "atom")
        self.assertEqual(self.get("/acorn/pic/own/../prefs.json")["error"], "no such picture")

    def test_progress_and_early_connection(self):
        t = self.acorn("beeb", "Zalaga")
        self.get("/acorn/api/title?id=" + urllib.parse.quote(t["id"]))
        end = time.time() + 5
        while not self.get("/acorn/api/progress")["connected"] and time.time() < end:
            time.sleep(0.05)
        self.assertEqual(self.get("/acorn/api/progress"), {"connected": True, "steps": []})

    def test_acorn_then_amiga(self):
        self.be("amiga")
        self.assertTrue(self.post("/acorn/api/play", id=self.acorn("beeb", "Zalaga")["id"])["ok"])
        t = self.game(lambda t: t.get("disks") and "unsupported" not in t)
        self.assertTrue(self.post("/amiga/api/play", section="games", key=t["key"])["ok"])
        self.assertEqual(self.fake.machine, "amiga")

    def test_other_board_over_bluetooth(self):
        self.be("beeb")
        self.fake.host = "acorn-1"
        r = self.post("/acorn/api/reset", how="break")
        self.assertFalse(r["ok"])
        self.assertFalse([c for _, c in self.fake.log if c.startswith("key ")])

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


class WhdDemos(unittest.TestCase):
    def test_a_demo_brings_its_own_disk(self):
        from .amiga import server
        hd = {"title": "Workbench 3.1 HD", "hdd": ["HDD/system.hdf", "HDD/games.hdf"], "options": {"I": 1, "Q": 2}}
        demo = server.whd_machine(hd, {"hdd": ["HDD/system.hdf", "HDD/demos.hdf"], "options": {"Q": 3}})
        self.assertEqual((demo["hdd"][1], demo["options"]), ("HDD/demos.hdf", {"I": 1, "Q": 3}))
        game = server.whd_machine(hd, {"dir": "M/Menace"})
        self.assertEqual((game["hdd"][1], game["options"]), ("HDD/games.hdf", {"I": 1, "Q": 2}))
        self.assertEqual(hd["options"], {"I": 1, "Q": 2})

    def test_a_list_without_the_demos_details_gets_them(self):
        from .amiga.cardlib import fill_demo_whd
        key = "Demos/J/Jesus on E's (1992)(LSD)"
        for disk, own, want in (("demos.hdf", None, "J/JesusOnEs"), ("games.hdf", None, None), ("demos.hdf", {"dir": "own"}, "own")):
            demo = {"key": key, **({"whd": own} if own else {})}
            fill_demo_whd({"workbench": [{"hdd": ["HDD/system.hdf", "HDD/" + disk]}], "demos": [demo]})
            self.assertEqual((demo.get("whd") or {}).get("dir"), want)
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, "amiga", "demo_whd.json"), encoding="utf-8") as a, open(
                os.path.join(here, "..", "android", "app", "src", "main", "assets", "amiga", "demo_whd.json"), encoding="utf-8") as b:
            self.assertEqual(a.read(), b.read())

    def test_the_check_finds_demos_by_their_site_name(self):
        from .amiga import whdcheck
        page = (b'<LI>2026-12-23 fixed: <a href="demos/Group_Menace.lha">Menace</a>\n<LI>2026-12-20 fixed: <a href="demos/Menace.lha">'
                b'Menace</a>\n<LI>2026-12-10 new: <a href="games/Menace.lha">Menace</a>\n<LI>2026-11-01 new: older\n')
        whd = {"title": "Menace", "dir": "M/Menace", "slaves": {"M.slave": {}}, "launch": [{"slave": "M.slave", "args": []}]}
        recs = [("demos", "M", 77, 1, {"title": "Menace", "whd": {**whd, "site": "Group_Menace"}}),
                ("games", "M", 1339, 1, {"title": "Menace", "whd": whd}), ("demos", "M", 78, 1, {"title": "No site", "whd": whd})]
        up = {"slave": "M.slave", "from": "1.0", "to": "1.1", "ok": True, "why": "", "data": b"new"}
        got = []
        with mock.patch.object(whdcheck.lha, "unpack", lambda d: {}), mock.patch.object(whdcheck, "offer", lambda r, f: [up]):
            checked, out = whdcheck.plan(recs, "2026-12-01", page, get=got.append, say=lambda *a: None)
        self.assertEqual(got, ["https://whdload.de/demos/Group_Menace.lha", "https://whdload.de/games/Menace.lha"])
        self.assertEqual((checked, [(o[0], o[2]) for o in out]), ("2026-12-23", [("demos", 77), ("games", 1339)]))
        self.assertEqual(out[0][4]["whd"]["update"]["adf"], "Launcher/whdupdate/demos-0077.adf")


if __name__ == "__main__":
    unittest.main(warnings="ignore")
