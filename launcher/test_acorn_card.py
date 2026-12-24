"""python -m launcher.test_acorn_card    (no board needed)

The Acorn title list on a pretended card, with one or two launchers changing it. The card's commands follow the Pico's lib.c and favs.c
(pico/tests/lib_test tests those). Needs the list make_list.py made; uses a few titles of it."""
import contextlib
import ftplib
import io
import json
import os
import shutil
import tempfile
import threading
import time
import unittest
from unittest import mock

from PIL import Image

from . import board, paths
from .acorn import adddisk, cardlist, mmb, records, server
from .amiga import cardlib, ftp_put, librecord, pictures

REAL = cardlist.STAGED
SOME = {"beeb/Z": ("Zalaga",), "electron/A": ("Alphatron",), "atom/G": ("Galaxians",), "disks/0": None}


def picture(colour):
    b = io.BytesIO()
    Image.new("RGB", (640, 400), colour).save(b, "WEBP")
    return b.getvalue()


class Card:
    """The card (a folder) with the board's rules: what may touch it while which machine runs."""

    def __init__(self, folder):
        self.dir, self.machine, self.shares, self.off = folder, "beeb", True, False
        self.bad, self.busy, self.cut = [], threading.RLock(), None

    def path(self, rel):
        return os.path.join(self.dir, *rel.strip("/").split("/"))

    def read(self, rel):
        with open(self.path(rel), "rb") as f:
            return f.read()

    def write(self, rel, data):
        os.makedirs(os.path.dirname(self.path(rel)), exist_ok=True)
        with open(self.path(rel), "wb") as f:
            f.write(data)

    def lines(self, key):
        rel = f"Launcher/acorn/{key}.txt"
        return self.read(rel).decode().splitlines() if os.path.exists(self.path(rel)) else []

    def rec(self, tid):
        sec, entry = tid.split("/")
        for d in os.listdir(self.path(f"Launcher/acorn/{sec}")):
            for line in self.lines(f"{sec}/{d[:-4]}"):
                if line.split("\t")[0] == entry:
                    return json.loads(line.split("\t", 2)[2])

    def command(self, line):
        with self.busy:
            w = line.split()
            if w[:2] == ["fav", "acorn"]:
                favs = self.read("Launcher/acorn/favorites.txt").decode().split()
                if len(w) == 2:
                    return [f"fav {f}" for f in favs] + [f"OK {len(favs)}"]
                favs = [f for f in favs if f != w[3]] + ([w[3]] if w[2] == "add" else [])
                self.write("Launcher/acorn/favorites.txt", "".join(f + "\n" for f in favs).encode())
                return ["OK"]
            assert w[:2] == ["lib", "acorn"], line
            v = self.read("Launcher/acorn/version.txt").decode().splitlines()
            keys = dict(x.split() for x in v[1:])
            if w[2] == "newentry":
                nxt = dict(x.split() for x in self.read("Launcher/acorn/next.txt").decode().splitlines())
                n = int(nxt[w[3]])
                nxt[w[3]] = n + 1
                self.write("Launcher/acorn/next.txt", "".join(f"{a} {b}\n" for a, b in nxt.items()).encode())
                return [f"OK {n}"]
            sec, entry = w[3].split("/")
            have = {x: next((y for y in self.lines(f"{sec}/{x}") if y.split("\t")[0] == entry), None)
                    for x in "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"}
            at = next((x for x, y in have.items() if y), None)
            rev = have[at].split("\t")[1] if at else "0"
            if w[2] == "put" and w[4] == "-" and at:
                return [f"ERROR: EXISTS {rev}"]
            if w[4] != "-" and rev != w[5]:
                return [f"ERROR: CHANGED {rev}"]
            new = int(v[0]) + 1
            if at:
                self.write(f"Launcher/acorn/{sec}/{at}.txt", "".join(y + "\n" for y in self.lines(f"{sec}/{at}") if y != have[at]).encode())
                keys[f"{sec}/{at}"] = new
            if w[2] == "put":
                body = self.read(f"Launcher/acorn/incoming/{w[6]}").decode()
                k = f"{sec}/{json.loads(body)['folder']}"
                self.write(f"Launcher/acorn/{k}.txt", "".join(y + "\n" for y in self.lines(k) + [f"{entry}\t{new}\t{body}"]).encode())
                keys[k] = new
            self.write("Launcher/acorn/version.txt", (f"{new}\n" + "".join(f"{a} {b}\n" for a, b in keys.items())).encode())
            return [f"OK {new}"]


class Ftp:
    def __init__(self, card):
        self.card = card

    def retrbinary(self, cmd, take):
        if not os.path.exists(self.card.path(cmd[5:])):
            raise ftplib.error_perm("550 not found")
        take(self.card.read(cmd[5:]))

    def storbinary(self, cmd, src):
        self.touch()
        self.card.write(cmd[5:], src.read())

    def touch(self):
        if self.card.machine == "atom" and not getattr(self, "forced", False):
            self.card.bad.append("write on the Atom")

    def size(self, path):
        return len(self.card.read(path))

    def delete(self, path):
        self.touch()
        if not os.path.exists(self.card.path(path)):
            raise ftplib.error_perm("550 not found")
        os.remove(self.card.path(path))

    def mkd(self, path):
        pass

    def voidcmd(self, line):
        pass

    sock = timeout = None
    quit = close = lambda self: None


class Board(board.Pico):
    """board.py's own rules, without a board."""

    def __init__(self, card):
        self.card, self.job, self.name = card, threading.Lock(), "test"

    shares = property(lambda self: self.card.shares, lambda self, v: None)

    def running(self, fresh=True):
        if self.card.off:
            raise OSError("no answer")
        return self.card.machine

    def addr(self, fresh=False):
        return "here"

    def command(self, line, timeout=8, on=("amiga",)):
        return self.card.command(line)


class Case(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        self.card = Card(os.path.join(self.dir, "card"))
        keys = []
        for key, titles in SOME.items():
            with open(os.path.join(REAL, *key.split("/")) + ".txt", encoding="utf-8") as f:
                lines = [x for x in f if json.loads(x.split("\t", 2)[2])["title"] in titles] if titles else f.readlines()[:40]
            self.assertTrue(lines, key)
            self.card.write(f"Launcher/acorn/{key}.txt", "".join(lines).encode())
            keys.append(key)
            for x in lines:
                m = json.loads(x.split("\t", 2)[2]).get("media")
                if m and titles:
                    with open(os.path.join(REAL, *m["shot"].split("/")), "rb") as f:
                        self.card.write("Launcher/acorn/" + m["shot"], f.read())
        self.card.write("Launcher/acorn/version.txt", ("1\n" + "".join(k + " 1\n" for k in keys) + "system 1\n").encode())
        self.card.write("Launcher/acorn/favorites.txt", b"beeb/1209\n")
        self.card.write("Launcher/acorn/next.txt", b"beeb 2000\nelectron 2000\natom 2000\ndisks 2000\n")
        with open(os.path.join(REAL, "system.json"), "rb") as f:
            self.card.write("Launcher/acorn/system.json", f.read())
        for p in (mock.patch.object(cardlist, "STAGED", os.path.join(self.dir, "none")), mock.patch.object(cardlib, "NAS", os.path.join(self.dir, "no", "nas")),
                  mock.patch.object(ftp_put, "connect", lambda host, check=None: Ftp(self.card)),
                  mock.patch.object(pictures, "read", lambda ftp, rel: self.card.read(rel)),
                  mock.patch.object(cardlist.AcornCard, "_work", lambda self: None)):      # saved when the test says so
            p.start()
            self.addCleanup(p.stop)
        self.a, self.b = self.client("a"), self.client("b")

    def client(self, name):
        with mock.patch.object(paths, "ACORN_DATA", os.path.join(self.dir, name)):
            c = cardlist.AcornCard(Board(self.card), "test")
        if not c.titles and not self.card.off:
            c.sync()
        return c

    def tearDown(self):
        self.assertEqual(self.card.bad, [])


class ListTests(Case):
    def test_change_reaches_the_card_and_the_others(self):
        self.a.change("beeb/1209", "notes", "press fire")
        self.assertEqual(self.a.titles["beeb/1209"]["rec"]["notes"], "press fire")       # shown at once
        self.assertNotEqual(self.card.rec("beeb/1209")["notes"], "press fire")
        self.assertTrue(self.a.flush(), self.a.why)
        self.assertEqual(self.card.rec("beeb/1209")["notes"], "press fire")
        self.assertTrue(self.b.sync())
        self.assertEqual(self.b.titles["beeb/1209"]["rec"], self.a.titles["beeb/1209"]["rec"])
        self.a.change("beeb/1209", "notes", "")
        self.a.flush()
        self.assertNotIn("notes", self.card.rec("beeb/1209"))
        self.assertFalse(self.a.sync())                     # its own change isn't news to it

    def test_two_launchers(self):
        self.a.change("beeb/1209", "notes", "mine")
        self.a.change("beeb/1209", "machine", "master")
        self.b.change("beeb/1209", "notes", "theirs")
        self.b.change("beeb/1209", "tested", "2026-12-24")
        self.assertTrue(self.b.flush() and self.a.flush())
        rec = self.card.rec("beeb/1209")
        self.assertEqual((rec["notes"], rec["machine"], rec["tested"]), ("theirs", "master", "2026-12-24"))
        self.assertEqual(self.a.titles["beeb/1209"]["rec"], rec)
        told = self.a.state()["told"]
        self.assertTrue(len(told) == 1 and "notes" in told[0], told)
        self.assertEqual(self.b.state()["told"], [])

    def test_fields_of_a_newer_launcher_stay(self):
        letter, rev, rec = self.b.record_for({"section": "beeb", "entry": 1209})
        with self.b.writing():
            self.b.put({**rec, "later": [1, 2]}, letter, rev, say=lambda x: None)
        self.a.change("beeb/1209", "about", "a game")
        self.assertTrue(self.a.flush())
        self.assertEqual((self.card.rec("beeb/1209")["later"], self.card.rec("beeb/1209")["about"]), ([1, 2], "a game"))

    def test_the_atom_waits(self):
        self.card.machine = "atom"
        self.a.change("atom/890", "notes", "A starts")
        self.a.change("atom/890", "fav", True)
        self.assertFalse(self.a.flush())
        self.assertEqual((self.a.why, self.a.state()["waiting"]), ("atom", 2))
        self.assertNotEqual(self.card.rec("atom/890").get("notes"), "A starts")
        again = self.client("a")                            # the launcher was closed meanwhile
        self.assertEqual(again.titles["atom/890"]["rec"]["notes"], "A starts")
        self.assertIn("atom/890", again.favourites)
        with mock.patch.object(Ftp, "forced", True, create=True):
            self.assertTrue(again.flush(force=True), again.why)
        self.assertEqual(self.card.rec("atom/890")["notes"], "A starts")
        self.assertEqual(self.card.read("Launcher/acorn/favorites.txt"), b"beeb/1209\natom/890\n")

    def test_reading_goes_on_while_the_atom_runs(self):
        self.b.change("beeb/1209", "notes", "new")
        self.b.flush()
        self.card.machine = "atom"
        self.assertTrue(self.a.sync())
        self.assertEqual(self.a.titles["beeb/1209"]["rec"]["notes"], "new")

    def test_an_old_core_is_left_alone(self):
        self.card.shares = False
        with self.assertRaises(board.AcornRuns):
            self.a.sync()
        self.a.change("beeb/1209", "notes", "x")
        self.assertFalse(self.a.flush())
        self.assertEqual(self.a.why, "acorn")
        self.card.machine = "amiga"
        self.assertTrue(self.a.flush())

    def test_board_off(self):
        self.card.off = True
        self.a.change("beeb/1209", "tested", "2026-12-24")
        self.assertFalse(self.a.flush())
        self.assertIn("no answer", self.a.why)
        self.card.off = False
        self.assertTrue(self.a.flush())
        self.assertEqual(self.card.rec("beeb/1209")["tested"], "2026-12-24")

    def test_undone_before_it_was_saved(self):
        self.a.change("beeb/1209", "fav", False)
        self.a.change("beeb/1209", "fav", True)
        self.a.change("beeb/1209", "notes", "x")
        self.a.change("beeb/1209", "notes", self.card.rec("beeb/1209")["notes"])
        self.assertEqual(self.a.pending, [])

    def test_removed_elsewhere(self):
        self.a.change("beeb/1209", "notes", "x")
        letter, rev, _ = self.b.record_for({"section": "beeb", "entry": 1209})
        with self.b.writing():
            self.b.remove({"section": "beeb", "entry": 1209, "lib_letter": letter, "lib_rev": rev})
        self.assertTrue(self.a.flush())
        self.assertNotIn("beeb/1209", self.a.titles)
        self.assertIn("removed", self.a.state()["told"][0])

    def test_pictures(self):
        first = self.card.read("Launcher/acorn/" + self.card.rec("beeb/1209")["media"]["shot"])
        d = "Launcher/acorn/" + librecord.media_dir("beeb", 1209)
        for colour in ("red", "blue"):
            self.a.change("beeb/1209", "media", self.a.keep_picture(picture(colour)))
            self.assertTrue(self.a.flush(), self.a.why)
            m = self.card.rec("beeb/1209")["media"]
            self.assertTrue(m["first"])
            self.assertEqual((self.card.read("Launcher/acorn/" + m["shot"]), self.card.read(d + "/first.webp")), (picture(colour), first))
            for n in m["screen"] + m["phone_files"]:
                self.assertTrue(self.card.read(f"{d}/{n}"))
        self.b.sync()                                       # the other launcher shows it, and can go back
        with open(self.b.media(m["shot"]), "rb") as f:
            self.assertEqual(f.read(), picture("blue"))
        self.b.change("beeb/1209", "media", "")
        self.assertTrue(self.b.flush(), self.b.why)
        self.assertEqual({k: v for k, v in self.card.rec("beeb/1209")["media"].items() if k != "stamp"}, {"none": True, "first": True})
        self.b.change("beeb/1209", "media", None)
        self.assertTrue(self.b.flush(), self.b.why)
        m = self.card.rec("beeb/1209")["media"]
        self.assertEqual(self.card.read("Launcher/acorn/" + m["shot"]), first)
        self.assertNotIn("first", m)
        self.assertFalse(os.path.exists(self.card.path(d + "/first.webp")))
        self.a.sync()
        with open(self.a.media(m["shot"]), "rb") as f:
            self.assertEqual(f.read(), first)

    def test_a_picture_changed_twice(self):
        self.a.change("beeb/1209", "media", self.a.keep_picture(picture("red")))
        self.b.change("beeb/1209", "media", self.b.keep_picture(picture("blue")))
        self.assertTrue(self.b.flush() and self.a.flush())
        self.assertEqual(self.card.read("Launcher/acorn/" + self.card.rec("beeb/1209")["media"]["shot"]), picture("blue"))
        self.assertIn("media", self.a.state()["told"][0])

    def test_the_page(self):
        l = server.Launcher.__new__(server.Launcher)
        l.card, l.live = self.a, None
        s = {x["id"]: x["titles"] for x in l.sections()}
        self.assertEqual([t["title"] for t in s["beeb"]], ["Zalaga"])
        self.assertNotIn("disks", s)
        v = l.view(l.title("beeb/1209"))
        self.assertTrue(v["plays"] and v["files"] and v["disk_name"] and v["controls"] and v["tested"] if "tested" in v else v["plays"])
        self.assertIn("/acorn/lib/media/beeb/12/1209/shot.webp", v["pic"])
        l.set_picture("beeb/1209", "")
        self.assertEqual(l.view(l.title("beeb/1209"))["pic"], "")
        self.assertTrue(l.view(l.title("beeb/1209"))["pic_fetched"])


class DiskTests(Case):
    def setUp(self):
        super().setUp()
        self.mmb = os.path.join(self.dir, "card.mmb")
        with open(self.mmb, "wb") as f:
            f.truncate(2 * mmb.PART)
            for part in range(2):
                f.seek(part * mmb.PART)
                f.write(bytes(16) + (bytes(15) + b"\xf0") * 511)
        self.c = adddisk.Local(self.mmb)
        self.c.write(adddisk.entry_at(1), adddisk.entry("USED"))
        self.free = min(n for n in range(2, 511) if n not in adddisk.taken(self.a))
        side = bytearray(mmb.DISK)
        side[:8], side[0x105], side[0x106], side[0x107] = b"MYDISK  ", 8, 0x33, 0x20
        side[8:16], side[0x108:0x110] = b"!BOOT  $", bytes((0, 0, 0, 0, 5, 0, 0, 2))
        side[512:517] = b"RUN\r\n"
        self.side = bytes(side)

    def add(self, name, data, electron=False, title=None, lib=None):
        lib = lib or self.a
        with lib.writing(force=True):
            return adddisk.add(lib, self.c, name, data, electron, title, log=lambda x: None)

    def test_one_side(self):
        tid = self.add("x.ssd", self.side)
        self.b.sync()
        rec, disk = self.b.titles[tid]["rec"], self.b.titles[f"disks/{self.free}"]["rec"]
        self.assertEqual((rec["title"], rec["disk"], rec["start"]), ("MYDISK", self.free, {"type": [f'OS."DIN 0 {self.free}"'], "shift": True}))
        self.assertEqual((disk["files"][0][0], disk["opt"], disk.get("adding")), ("$.!BOOT", 3, None))
        self.assertEqual(self.c.read(adddisk.disk_at(self.free), mmb.DISK), self.side)
        self.assertEqual(self.c.read(adddisk.entry_at(1), 4), b"USED")
        self.assertEqual(self.add("x.ssd", self.side, True, "Elk").split("/")[0], "electron")
        self.assertEqual(self.a.titles["disks/511"]["rec"]["profile"], "electron")

    def test_two_sides(self):
        both = b"".join(self.side[i:i + 2560] * 2 for i in range(0, mmb.DISK, 2560))
        tid = self.add("x.dsd", both, title="Two")
        rec = self.a.titles[tid]["rec"]
        n = rec["disk"]
        self.assertTrue(n >= 20 and rec["title"] == "Two")
        self.assertEqual(rec["start"]["type"], [f'OS."DIN 0 {n}":OS."DIN 2 {n + 1}"'])
        self.assertEqual((self.a.titles[f"disks/{n}"]["rec"]["second"], self.a.titles[f"disks/{n + 1}"]["rec"]["first"]), (n + 1, n))

    def test_refused(self):
        before = self.card.read("Launcher/acorn/version.txt"), adddisk.tables(self.c)
        for name, data in (("x.ssd", self.side + b"1"), ("x.adf", self.side), ("x.ssd", bytes(1000))):
            self.assertRaises(adddisk.Problem, self.add, name, data)
        self.assertEqual(before, (self.card.read("Launcher/acorn/version.txt"), adddisk.tables(self.c)))

    def test_both_take_the_same_slot(self):
        real, once = adddisk.plan, []

        def plan(*a):                                       # b adds a disk between a's look and a's record
            out = real(*a)
            if not once:
                once.append(1)
                self.add("y.ssd", self.side, title="Other", lib=self.b)
            return out
        with mock.patch.object(adddisk, "plan", plan):
            tid = self.add("x.ssd", self.side, title="Mine")
        self.b.sync()
        slots = {t["rec"]["title"]: t["rec"]["disk"] for t in self.b.titles.values() if t["rec"].get("added") and t["rec"]["section"] == "beeb"}
        self.assertEqual(slots["Other"], self.free)
        self.assertGreater(slots["Mine"], self.free)
        self.assertEqual(self.a.titles[tid]["rec"]["title"], "Mine")

    def cut(self, when):
        real = adddisk.Local.write
        count = []

        def write(c, at, data):
            count.append(1)
            if len(count) == when:
                raise adddisk.Problem("cut off")
            real(c, at, data)
        with mock.patch.object(adddisk.Local, "write", write), contextlib.suppress(adddisk.Problem):
            self.add("x.ssd", self.side)

    def finish(self):
        self.b.sync()
        self.assertEqual(adddisk.unfinished(self.b), [[self.free]])
        with self.b.writing(force=True):
            r = adddisk.finish(self.b, self.c, [self.free], log=lambda x: None)
        self.assertEqual(adddisk.unfinished(self.b), [])
        return r

    def test_cut_off_before_the_disk_was_whole(self):
        self.cut(1)
        self.assertIsNone(self.finish())
        self.assertNotIn(f"disks/{self.free}", self.b.titles)

    def test_cut_off_after_it(self):
        with mock.patch.object(adddisk, "_records", side_effect=adddisk.Problem("cut off")), contextlib.suppress(adddisk.Problem):
            self.add("x.ssd", self.side)
        tid = self.finish()
        self.assertEqual(self.b.titles[tid]["rec"]["disk"], self.free)
        self.assertEqual(records.file_line(self.b.titles[f"disks/{self.free}"]["rec"], "$.!BOOT"), f'OS."DIN 0 {self.free}":OS."RUN :0.$.!BOOT"')


if __name__ == "__main__":
    unittest.main(warnings="ignore")
