"""The Amiga side: amiga-tango's web/server.py (at cf26a77) as a part of the multicore launcher, under /amiga/.

Changed from the original: the telnet link is ../board.py (it refuses everything but harmless questions while an Acorn runs),
Play and the other jobs that start the Amiga switch the board to it first, files are found through ../paths.py, and adding,
editing and removing titles isn't here yet (amiga-tango's addtitle.py writes into its own repo).
"""
import io
import json
import os
import re
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler

from .. import paths
from . import addtitle
from . import cardlib          # the master title list on the Tang's card
from . import ftp_put           # tools/ (addtitle put it on the path)
from . import pictures
from . import sysdata
from . import whdlaunch         # tools/whdlaunch.py: the WHDLoad launch floppy
from . import whdupdate         # tools/whdupdate.py: the slave update floppy
from . import whdpack           # tools/whdpack.py: adding a WHDLoad game from a ready-made pack

from ..board import AMIGAS, MACHINES

HERE = os.path.dirname(os.path.abspath(__file__))
STARTS_AMIGA = ("/api/play", "/api/playwhd", "/api/whdupdate", "/api/whdpack/install")
HDD_SETTLE_MS = 500      # between mounting DH0 and DH1, see play()
EXACT, EXACT_NAME = "a500", "A500 exact 68000"  # the exact-68000 core ("cores" in system.json) and the machine the Machines page offers for it
WHD_WORKBENCH = whdlaunch.WORKBENCH        # the machine and hard disks Play WHDLoad uses (workbench.json)
WHD_LAUNCH_ADF = whdlaunch.CARD_PATH        # the launch floppy on the card
SAVED_DIR = "Saved"      # My disks on the Pico's card (src/FPGA-Companion/src/disks.c)

# The machines (A500, A500+, ...) are defined once: "machines" in web/workbench.json, put in the card's title list
# (system.json) by tools/make_library.py; self.machines holds them (reload_catalog).
# what a title's page shows when it is opened, not in the lists (they would be several MB)
DETAIL_ONLY = ("description", "links", "manual_links", "source", "match", "description_source", "about", "publisher")


PAD_INPUTS = ("up", "down", "left", "right", "lup", "ldown", "lleft", "lright", "cross", "circle", "square", "triangle",
              "l1", "r1", "l2", "r2", "l3", "r3", "share")   # Options opens the menu: not mappable (padmap.c)
STICK_INPUTS = ("lup", "ldown", "lleft", "lright")   # the left stick apart from the D-pad: Pico ble2b38 and later


def load_json(path, default):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def quote(s):
    """One quoted argument of a Pico shell command (as the screens' wifiparse::quote)."""
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def whd_machine(hd, w):
    """The WHDLoad Workbench for one title: the title's own disks and machine letters go first (the demos are on
    demos.hdf, not games.hdf)."""
    return {**hd, "hdd": w.get("hdd") or hd.get("hdd"), "options": {**hd.get("options", {}), **w.get("options", {})}}


class Launcher:
    def __init__(self, pico, card, settle_ms=1500):
        self.pico = pico
        self.menu_cache = None                  # (Pico version, the core's options from 'menu')
        self.card = card                        # cardlib.CardLib: the list on the Tang's card (main() waits for it)
        self.settle_ms = settle_ms
        self.reload_catalog()

    # ---------------------------------------------------------------- the titles
    def reload_catalog(self):
        """All four sections, again after a title is added, edited or removed: from the list on the Tang's card
        (cardlib.py: the last copy read when the Pico is off). The PC's own files are no longer a source (stage 6,
        2026-12-10): every change goes through the list."""
        lib = self.card.build()
        # the machine chosen per game is in the list ("machine"), shared by every device
        self.overrides = {t["key"]: t["machine"] for s in lib["sections"] for t in s["titles"] if t.get("machine")}
        # the machines: one definition, system.json in the card's list (2026-12-08).
        # None there: no Play (an error says so), never a guess
        sysj = lib.get("system") or {"machines": lib.get("machines")}
        defs = sysj.get("machines") if isinstance(sysj.get("machines"), dict) else {}
        order = [n for n in sysj.get("profiles", []) if n in defs] + [n for n in defs if n not in sysj.get("profiles", [])]
        self.machines = {n: {k: int(v) for k, v in defs[n].items()} for n in order}
        self.cores = {n: c for n, c in (sysj.get("cores") or {}).items() if n in defs}      # machines on another core than the normal Amiga's
        if not self.machines:
            print("title list: NO MACHINES DEFINED (system.json has no \"machines\"): Play will refuse; tools/machines.py --init")
        for t in lib["sections"][0]["titles"]:
            if self.machines and t["profile"] not in self.machines:
                print(f"{t['title']}: no machine called {t['profile']} in the list")
        self.kickstarts = lib["kickstarts"]
        self.titles = {(s["id"], t["key"]): t for s in lib["sections"] for t in s["titles"]}
        self.lib_gen = getattr(self, "lib_gen", 0) + 1  # in /api/state: an open page reloads the list when it changes
        light = {"system": sysdata.name, "source": "card", "kickstarts": self.kickstarts, "profiles": list(self.machines),
                 "lib_gen": self.lib_gen,
                 "sections": [{"id": s["id"], "name": s["name"],
                               "titles": [{k: v for k, v in t.items() if k not in DETAIL_ONLY} for t in s["titles"]]}
                              for s in lib["sections"]]}
        self.sections_json = json.dumps(light, separators=(",", ":")).encode()
        self.count = sum(len(s["titles"]) for s in lib["sections"])

    def title(self, section, key):
        t = self.titles.get((section, key))
        if not t:
            raise ValueError("no such title")
        return t

    def profile_of(self, t):
        if t.get("system"):
            return t["profile"]                 # a Workbench defines its own machine
        return self.overrides.get(t["key"]) or t.get("profile") or ("A1200" if t.get("aga") else "A500")

    def not_exact(self, d):
        """Why settings d can't run on the exact-68000 core, or None (docs/core-68000.md): it has no 68020 and no AGA, and
        Kickstart 3.1 is the A1200's, which needs a 68020."""
        ks = str(self.kickstarts.get(str(d.get("K", 0)), ""))
        return ("it has no 68020" if d.get("T", 0) else "it has no AGA" if d.get("C", 0) == 3 else
                f"Kickstart {ks} needs a 68020 here" if ks.startswith("3") else None)

    def core_of(self, t):
        """The core a title plays on: "a500" when its machine is on it and can run there, else the normal one."""
        p = self.profile_of(t)
        ok = self.cores.get(p) == EXACT and not self.not_exact({**self.machines.get(p, {}), **t.get("options", {})})
        return EXACT if ok else "amiga"

    def drives_why(self, t):
        """The floppy drives a title plays with, and why (2026-12-14): its own "drives" (1-4, in its record), else its
        machine's D (0-3, in system.json), else automatic: one per disk, up to 4 (a hard-disk title 2)."""
        own = t.get("drives")
        if isinstance(own, int) and 1 <= own <= 4:
            return own, "this title's own choice"
        profile = self.profile_of(t)
        d = self.machines.get(profile, {}).get("D")
        if isinstance(d, int) and 0 <= d <= 3:
            return d + 1, f"the {profile} machine's setting"
        if t.get("hdd") or t.get("system"):
            return 2, "automatic: a hard-disk title gets 2, room for one of My disks"
        return min(4, max(1, len(t.get("disks", [])))), "automatic: one drive per disk, up to 4"

    def drives_of(self, t):
        return self.drives_why(t)[0]

    def plan_of(self, t, own=True):
        """Which disk Play puts in each drive (index into t["disks"], -1 empty, or a name: one of My disks), one per
        drive: the title's own "plan" (record field, 2026-12-14) where it has one, else disk k in DF(k), never twice."""
        n, disks = self.drives_of(t), len(t.get("disks", []))
        saved = t.get("plan") if own and isinstance(t.get("plan"), list) else []
        plan = []
        for d in range(n):
            v = saved[d] if d < len(saved) and (isinstance(saved[d], int) and -1 <= saved[d] < disks
                                                or isinstance(saved[d], str) and my_disk_name(saved[d])) else None
            plan.append(v)
        for d in range(n):                      # drives the saved plan doesn't cover: the default, if not used already
            if plan[d] is None:
                plan[d] = d if d < disks and d not in plan else -1
        return plan

    def set_title_plan(self, section, key, plan):
        """A title's own plan (list of disk indices, -1 empty), or None: back to the default."""
        t = self.title(section, key)
        if plan is not None:
            disks = len(t.get("disks", []))
            if (not isinstance(plan, list) or not 1 <= len(plan) <= 4
                    or any(not (isinstance(v, int) and -1 <= v < disks or isinstance(v, str) and my_disk_name(v))
                           for v in plan)):
                raise ValueError("a plan is 1-4 disk numbers or My disks")
            used = [v for v in plan if v != -1]
            if len(used) != len(set(used)):
                raise ValueError("a disk can only be in one drive")
            if plan == self.plan_of(t, own=False)[:len(plan)] and len(plan) == self.drives_of(t):
                plan = None                     # the default again: nothing to keep
        def change(rec):
            if plan is None:
                rec.pop("plan", None)
            else:
                rec["plan"] = plan
        self.card_change(t, change)
        t = self.title(section, key)
        return {"ok": True, "log": [f"{t['title']}: " + ", ".join(
            f"DF{d} " + (f"my disk {v}" if isinstance(v, str) else "empty" if v < 0 else t['disks'][v]['label'])
            for d, v in enumerate(self.plan_of(t)))]}

    def set_title_drives(self, section, key, n):
        """A title's own drive count (1-4) in its record, or None: back to the system's setting."""
        t = self.title(section, key)
        if n is not None and (not isinstance(n, int) or not 1 <= n <= 4):
            raise ValueError("1 to 4 drives")
        def change(rec):
            if n is None:
                rec.pop("drives", None)
            else:
                rec["drives"] = n
        self.card_change(t, change)
        t = self.title(section, key)
        return {"ok": True, "log": [f"{t['title']}: {n or 'default'} drive(s) (in the title list)"],
                "drives_now": self.drives_of(t)}

    def set_profile(self, section, key, profile):
        t = self.title(section, key)
        if t.get("system"):
            raise ValueError("a Workbench's machine is set in workbench.json")
        if profile is not None and profile not in self.machines:
            raise ValueError("no such profile")
        def change(rec):
            if profile is None:
                rec.pop("machine", None)
            else:
                rec["machine"] = profile
        self.card_change(t, change)
        t = self.title(section, key)
        return {"ok": True, "log": [f"{t['title']}: {profile or 'default'} machine (in the title list)"],
                "profile": self.profile_of(t)}

    def whd_check(self):
        """Check for WHDLoad slave updates (tools/whdcheck.py, whdload.de's list of changes): new offers go into the
        title list with their floppies on the card, as every client then offers them."""
        from . import whdcheck
        log = []
        self.card.sync()
        try:
            whdcheck.run(self.card, self.pico.addr(), send=True, say=log.append)
        except ValueError as e:
            return {"ok": False, "log": log + [str(e)]}
        self.reload_catalog()
        return {"ok": True, "log": log}

    def card_change(self, t, change):
        """Changes one title's record in the list on the card through the Pico (change(rec) edits it), at the rev
        this launcher read it at; another device's change in between is refused, and the list is read again."""
        try:
            letter, rev, rec = self.card.record_for(t)
            change(rec)
            self.card.put(rec, letter, rev)
        except cardlib.Changed:
            self.card.sync()
            self.reload_catalog()
            raise ValueError("this title was changed on another device: the list is read again, try once more")
        self.reload_catalog()

    # ---------------------------------------------------------------- commands
    def run(self, steps, timeout=8):
        log, ok = [], True
        for cmd in steps:
            if cmd.startswith("pause "):                # a wait, not sent to the Pico
                time.sleep(int(cmd.split()[1]) / 1000)
                continue
            good, reply = self.pico.ok(cmd, timeout)
            log.append(f"> {cmd}")
            log.extend(reply)
            if not good:
                ok = False
                break
        return {"ok": ok, "log": log}

    def play_whd(self, section, key, launch=0):
        """A game's WHDLoad version from games.hdf (tools/whdlaunch.py): the "Workbench 3.1 HD" machine and disks,
        with the launch floppy in DF0 holding this game's start line. The floppy is written while the Amiga is
        held in reset and before it is mounted (the Pico's FTP refuses a mounted file)."""
        t = self.title(section, key)
        w = t.get("whd")
        if not w:
            raise ValueError("this title has no WHDLoad version on games.hdf")
        if not isinstance(launch, int) or not 0 <= launch < len(w["launch"]):
            raise ValueError("no such WHDLoad start")
        hd = self.titles.get(("workbench", WHD_WORKBENCH))
        if not hd:
            raise ValueError(f"no '{WHD_WORKBENCH}' in workbench.json")
        x = w["launch"][launch]
        block = whdlaunch.data_block(whdlaunch.script(f"DH1:{w['dir']}", x["slave"], x["args"]))
        # the Workbench's machine, the game's pad mapping (entry, section)
        game = {**whd_machine(hd, w), "disks": [{"label": "launch", "path": WHD_LAUNCH_ADF}], "section": section}
        game.pop("entry", None)
        if "entry" in t:
            game["entry"] = t["entry"]

        def write_launch():
            log = ["> eject 0"] + self.pico.command("eject 0")
            ftp = ftp_put.connect(self.pico.addr())
            try:
                if ftp_put.remote_size(ftp, WHD_LAUNCH_ADF) != len(whdlaunch.empty()):
                    ftp.storbinary(f"STOR {WHD_LAUNCH_ADF}", io.BytesIO(whdlaunch.empty()))
                    log.append(f"(made {WHD_LAUNCH_ADF} on the card)")
                ftp.storbinary(f"STOR {WHD_LAUNCH_ADF}", io.BytesIO(block), rest=whdlaunch.DATA_OFFSET)
            finally:
                ftp.close()
            log.append(f"(launch disk: {w['title']}" + (f" / {x['label']}" if len(w["launch"]) > 1 else "") + ")")
            return log

        result = self.play(section, key, t=game, prepare=write_launch)
        return result

    def whd_update(self, section, key, launch=0):
        """Update a game's WHDLoad slave(s) on games.hdf from the official installs (tools/whdupdate.py): the update
        floppy (volume WHDLAUNCH, so S:User-Startup runs it) goes to the card while the Amiga is held in reset, then
        the "Workbench 3.1 HD" machine boots with it in DF0; the Amiga copies the slave in and starts the game."""
        t = self.title(section, key)
        w = t.get("whd")
        if not w:
            raise ValueError("this title has no WHDLoad version on games.hdf")
        if not isinstance(launch, int) or not 0 <= launch < len(w["launch"]):
            raise ValueError("no such WHDLoad start")
        ups = self.whd_updates(t)
        if not ups:
            raise ValueError("no slave update for this game")
        hd = self.titles.get(("workbench", WHD_WORKBENCH))
        if not hd:
            raise ValueError(f"no '{WHD_WORKBENCH}' in workbench.json")
        x = w["launch"][launch]
        path = self.whd_update_path(t)
        # writable (P 0): the Amiga writes "done" on the floppy when the copy worked (docs/whdupdate-done-2026-12-03.md)
        game = {**whd_machine(hd, w), "disks": [{"label": "update", "path": path}], "section": section}
        game["options"]["P"] = 0
        game.pop("entry", None)
        if "entry" in t:
            game["entry"] = t["entry"]

        def write_update():
            log = ["> eject 0"] + self.pico.command("eject 0")
            ftp = ftp_put.connect(self.pico.addr())
            try:
                if path != whdupdate.CARD_PATH and ftp_put.remote_size(ftp, path):
                    # the game's own floppy, made by tools/build_whdupdate_disks.py for every client: used as it is
                    log.append(f"(update floppy {path} on the card)")
                else:
                    adf = whdupdate.disk(w["dir"], ups, (x["slave"], x["args"]))
                    ftp.storbinary(f"STOR {path}", io.BytesIO(adf))
                    if ftp_put.remote_size(ftp, path) != len(adf):
                        raise ValueError("the update floppy did not arrive whole on the card")
            finally:
                ftp.close()
            return log + [f"(update: {u['slave']} {u['from']} -> {u['to']})" for u in ups]

        result = self.play(section, key, t=game, prepare=write_update, save=False)
        if result.get("ok"):
            # the Amiga does the copy after this returns and writes "done" on the floppy: the page watches for it
            # (whd_update_state), which records it in the title list ("whd.updated")
            result["log"].append("The Amiga copies the new slave in as it starts (watch its screen), then runs the game.")
        return result

    def whd_updates(self, t):
        """A game's slave updates, as the title list has them."""
        return [u for u in t["whd"].get("update", []) if u.get("ok")]

    def whd_update_path(self, t):
        """The game's update floppy on the card: its own (Launcher/whdupdate/<section>-<entry>.adf, shared with the
        screens and phones), or the launcher's single one for a title without an entry number."""
        if t.get("whd", {}).get("update_adf"):
            return t["whd"]["update_adf"]       # named in the title list
        return whdupdate.disk_path(t["section"], t["entry"]) if "entry" in t else whdupdate.CARD_PATH

    def whd_update_state(self, section, key):
        """Has the Amiga finished this game's slave update? Reads the floppy's done marker (the Pico's whddone, or FTP
        on an older Pico). When done, the update is recorded in the title list ("whd.update" -> "whd.updated"), so no
        device offers it again."""
        t = self.title(section, key)
        w = t.get("whd")
        if not w:
            return {"state": "none"}
        ups = self.whd_updates(t)
        if not ups:
            return {"state": "none"}
        path = self.whd_update_path(t)
        if path == whdupdate.CARD_PATH:
            return {"state": "unknown"}        # the shared floppy may hold another game's update
        try:
            done = whdupdate.card_done_state(self.pico.addr(), path, self.pico.command)
        except Exception as e:
            return {"state": "unknown", "error": str(e)}
        if done is None:
            return {"state": "unknown"}
        if not done:
            return {"state": "not done"}
        def done_(rec):            # and in the title list, so no device offers it again
            rec.setdefault("whd", {}).pop("update", None)
            rec["whd"]["updated"] = [{k: u[k] for k in ("slave", "from", "to") if k in u} for u in ups]
        self.card_change(t, done_)
        return {"state": "done", "recorded": [f"{u['slave']}: {u['from']} -> {u['to']}" for u in ups]}

    # ---------------------------------------------------------------- adding a WHDLoad version (Part B)
    # docs/whdload-add-game-design-2026-12-11.md: a ready-made pack (.lha) from a file or ftp.grandis.nu is read here,
    # then the Amiga (Networking Workbench + install floppy) fetches it from the Pico over PPP, checks and unpacks it
    # into Games:<letter>/; when its floppy says OK, the title's whd block is written to the list.
    WHD_NET_WORKBENCH = "Workbench 3.1 Networking"

    def whdpack_find(self, text):
        return {"ok": True, "packs": [{"path": p, "name": p.rpartition("/")[2], "size": n}
                                      for p, n in whdpack.grandis_find(text or "")]}

    NEW_PREFIX = "new:"                  # the key of a title not in the list yet (New WHDLoad game): new:<its title>

    def whdpack_title(self, section, key):
        """The title a pack is for: one in the list, or (key new:<title>) a new game, made only when the install works."""
        if key and key.startswith(self.NEW_PREFIX):
            title = key[len(self.NEW_PREFIX):].strip()
            if not title or len(title) > 80 or any(c in title for c in '/:\\"'):
                raise ValueError("give the game a name (no / : \\ or \")")
            same = [t for t in self.titles.values() if t["section"] == "games" and t["title"].lower() == title.lower()]
            if same:
                raise ValueError(f"{title} is already in the list: use Add WHDLoad version on its page")
            return {"title": title, "section": "games", "folder": whdpack.letter_of(title), "new": True}
        return self.title(section, key)

    def whdpack_prepare(self, section, key, path=None, name=None, data_b64=None):
        """Read a pack (from grandis: path; or uploaded: name + data_b64) for a title; keep it for whdpack_install."""
        import base64
        t = self.whdpack_title(section, key)
        if t.get("whd"):
            raise ValueError(f"{t['title']} already has a WHDLoad version ({t['whd']['dir']})")
        if path:
            if not path.startswith(whdpack.GRANDIS_DIR + "/"):
                raise ValueError("not a grandis pack")
            data, name = whdpack.grandis_get(path), path.rpartition("/")[2]
        elif data_b64:
            data = base64.b64decode(data_b64)
        else:
            raise ValueError("no pack given")
        try:
            pack = whdpack.read(data, name or "")
        except whdpack.Error as e:
            raise ValueError(f"{name}: {e}")
        letter = t.get("folder") or whdpack.letter_of(t["title"])
        block = whdpack.whd_block(pack, letter)
        clash = [o["title"] for o in self.titles.values()
                 if o.get("whd") and o["whd"].get("dir", "").lower() == block["dir"].lower()]
        if clash:
            raise ValueError(f"DH1:{block['dir']} is already used by {', '.join(clash)}")
        self.whd_packs = getattr(self, "whd_packs", {})
        self.whd_packs[(section, key)] = {"pack": pack, "data": data, "name": name, "letter": letter}
        return {"ok": True, "name": name, "drawer": pack["drawer"], "dir": block["dir"], "files": len(pack["files"]),
                "size": pack["size"], "unpacked": pack["data_size"], "minutes": max(1, round(pack["size"] / 9000 / 60 + 0.5)),
                "slaves": [f"{n}: {v['release'] or '(no version line)'}" for n, v in pack["slaves"].items()],
                "launch": [x["label"] + ("  " + " ".join(x["args"]) if x["args"] else "") for x in pack["launch"]]}

    def whdpack_install(self, section, key):
        """Send the prepared pack and its install floppy to the card and boot the Networking Workbench with it."""
        t = self.whdpack_title(section, key)
        job = getattr(self, "whd_packs", {}).get((section, key))
        if not job:
            raise ValueError("read the pack first")
        net = self.titles.get(("workbench", self.WHD_NET_WORKBENCH))
        if not net:
            raise ValueError(f"no '{self.WHD_NET_WORKBENCH}' in the Workbench list")
        pack, letter = job["pack"], job["letter"]
        game = {**net, "disks": [{"label": "install", "path": whdpack.CARD_FLOPPY}], "section": "workbench",
                "options": {**net.get("options", {}), "P": 0}}          # writable: the Amiga writes its result on it
        game.pop("entry", None)

        def send():
            log = ["> eject 0"] + self.pico.command("eject 0")
            adf = whdpack.disk(pack, letter, t["title"])
            ftp = ftp_put.connect(self.pico.addr())
            try:
                for path, data in ((whdpack.CARD_PACK, job["data"]), (whdpack.CARD_FLOPPY, adf)):
                    ftp.storbinary(f"STOR {path}", io.BytesIO(data))
                    if ftp_put.remote_size(ftp, path) != len(data):
                        raise ValueError(f"{path} did not arrive whole on the card")
            finally:
                ftp.close()
            return log + [f"(pack {job['name']}, {len(job['data']) // 1024} KB, and the install floppy on the card)"]

        result = self.play("workbench", self.WHD_NET_WORKBENCH, t=game, prepare=send, save=False)
        if result.get("ok"):
            self.whd_job = {"section": section, "key": key, "started": time.time()}
            result["log"].append(f"The Amiga now fetches the pack over the network and unpacks it into "
                                 f"DH1:{letter}/{pack['drawer']} (about {max(1, round(pack['size'] / 9000 / 60 + 0.5))} min "
                                 f"plus the boot): watch its screen. The game starts when it is done.")
        return result

    def whdpack_state(self, section, key):
        """The install's result from its floppy: running / done (whd block written) / failed (why)."""
        job = getattr(self, "whd_job", None)
        if not job or (job["section"], job["key"]) != (section, key):
            return {"state": "none"}
        done = whdupdate.card_done_state(self.pico.addr(), whdpack.CARD_FLOPPY, self.pico.command)
        if not done:
            return {"state": "running", "seconds": int(time.time() - job["started"])}
        ftp = ftp_put.connect(self.pico.addr())
        try:
            buf = io.BytesIO()
            ftp.retrbinary(f"RETR {whdpack.CARD_FLOPPY}", buf.write)
        finally:
            ftp.close()
        ok, why = whdpack.result(buf.getvalue())
        if ok is None:
            return {"state": "running", "seconds": int(time.time() - job["started"])}
        self.whd_job = None
        if not ok:
            return {"state": "failed", "why": why}
        p = self.whd_packs.pop((section, key))
        block = whdpack.whd_block(p["pack"], p["letter"])
        if key.startswith(self.NEW_PREFIX):
            # a new game: its record (no disks of its own, only the WHDLoad version), as a title added on this system
            title = key[len(self.NEW_PREFIX):].strip()
            entry = self.card.newentry("games")
            rec = {"title": title, "entry": entry, "section": "games", "folder": p["letter"],
                   "key": f"{p['letter']}/{title}", "lang": "en", "aga": block["aga"], "disks": [],
                   "added": True, "whd": block}
            self.card.put(rec, "-", 0)
            self.reload_catalog()
            return {"state": "done", "dir": block["dir"], "key": rec["key"]}
        self.card_change(self.title(section, key), lambda rec: rec.__setitem__("whd", block))
        return {"state": "done", "dir": block["dir"], "key": key}

    def play(self, section, key, t=None, prepare=None, save=True):
        """t: a made-up title (play_whd) in place of the catalog's; prepare(): run while the Amiga is held in reset,
        before the disks are mounted, returns log lines (raises on failure). save: the Pico keeps the disks and
        machine on its card ("save quiet"), so a power-on starts this game again; off for one-off jobs (the slave
        update floppy, a WHDLoad pack install)."""
        t = t or self.title(section, key)
        if "unsupported" in t:
            return {"ok": False, "log": [t["unsupported"]]}
        profile = self.profile_of(t)
        if profile not in self.machines:
            return {"ok": False, "log": [f"no machine called {profile} is defined in the title list (system.json)"
                                         if self.machines else "no machines are defined in the title list (system.json)"]}
        opts = self.pico.options()
        want = {**self.machines[profile], **t.get("options", {})}
        want.pop("D", None)                             # the drives: drives_of() below (title, machine, system)
        if not t.get("hdd") and "I" not in want:
            # No hard disk: IDE off. Left on (from an HD Workbench), DH0/DH1 mount and take chip RAM: Banshee (AGA)
            # stopped at "not enough memory", Pinball Illusions (AGA) at "Out of memory or table file missing".
            want["I"] = 0
        changes = [f"set {k} {v}" for k, v in want.items() if opts.get(k) != v]
        nd = self.drives_of(t)
        if opts.get("D") != nd - 1:
            changes.append(f"set D {nd - 1}")
        plan = self.plan_of(t)                          # which disk in which drive (the title's own, or 1, 2, 3...)
        mine = [v for v in plan[:nd] if isinstance(v, str)]
        if mine:                                        # one of My disks in the plan: writing on (to save to it)
            have = {l[:-4] for l in self.pico.command(f"ls {SAVED_DIR}") if l.lower().endswith(".adf")}
            missing = [v for v in mine if v not in have]
            if missing:
                return {"ok": False, "log": [f"my disk \"{missing[0]}\" is not on the card: choose another for the plan"]}
            if opts.get("P") != 0:
                changes.append("set P 0")
        elif "P" not in want and opts.get("P") != 1:
            changes.append("set P 1")                   # Play write-protects the floppies again, as the screens
        disks = []
        for drive in range(4):                          # the drives above nd emptied too: they are off
            v = plan[drive] if drive < nd else -1
            if isinstance(v, str):
                disks.append(f"mount {drive} {SAVED_DIR}/{v}.adf")
            elif v >= 0:
                disks.append(f"mount {drive} {t['disks'][v]['path']}")
            else:
                disks.append(f"eject {drive}")
        if t.get("hdd"):
            # DH0 and DH1 are drives 4 and 5. The floppies stay empty: a disk
            # in DF0 would boot first, ahead of the hard disk.
            hdds = [t["hdd"]] if isinstance(t["hdd"], str) else t["hdd"]
            # One at a time: the core reads each new image's RDB for its
            # geometry, and two reads asked for at once both get DH0's.
            for k, path in enumerate(hdds[:2]):
                disks += ([f"pause {HDD_SETTLE_MS}"] if k else []) + [f"mount {4 + k} {path}"]
            if len(hdds) < 2:
                disks.append("eject 5")

        # Hold the Amiga in reset BEFORE anything changes under it. Swapping a
        # hard-disk image under a running Amiga lets a write land in the wrong
        # place (a damaged system image was found with a PFS3 bitmap block over
        # its partition's first block, so DH0 vanished: "No disk present").
        # Changing CPU, memory or Kickstart under a running program also
        # crashes it (Guru). So: hold, change disks and machine, then release.
        result = {"ok": False, "log": []}
        try:
            result = self.run(["reset hold"])           # also clears the Pico's pad mapping (padmap)
            if result["ok"] and prepare:
                try:
                    result["log"] += prepare()
                except Exception as e:
                    result["log"].append(f"ERROR: {e}")
                    result["ok"] = False
            if result["ok"]:
                more = self.run(disks + changes)
                result["log"] += more["log"]
                result["ok"] = more["ok"]
            if result["ok"] and "entry" in t:
                result["log"] += self.padmap_load(t)
            if result["ok"] and save:
                result["log"] += self.save_settings()
        finally:
            release = self.run(["reset release"])           # never leave it held
        result["log"] += release["log"]
        result["ok"] = result["ok"] and release["ok"]
        # A reset keeps RAM, so the first boot after a Kickstart switch
        # finds the old Kickstart's system structures and 1.3 -> 3.1
        # crashed (Guru 80000006). Once the new Kickstart has built its
        # own, a second reset boots cleanly, as a second Play always did.
        if result["ok"] and self.settle_ms and any(c.startswith("set K ") for c in changes):
            time.sleep(self.settle_ms / 1000)
            settle = self.run(["reset"])
            result["log"] += [f"(second reset after {self.settle_ms} ms: Kickstart changed)"] + settle["log"]
            result["ok"] = settle["ok"]
        result["profile"] = profile
        return result

    def save_settings(self):
        """The disks and machine just set, saved on the Pico's card (its amiga.ini, as the OSD's Save) while the Amiga
        is still held, so a power-on starts the last game played (2026-12-19). "quiet": no "Settings saved" box over
        the picture (an older Pico ignores the word and shows it). Not saved is no failure: Play carries on."""
        try:
            reply = self.pico.command("save quiet")
        except Exception as e:
            reply = [f"ERROR: {e}"]
        log = ["> save quiet"] + reply
        if not any(l.strip() == "OK" for l in reply):
            log.append("(settings not saved: after a power-off the Amiga starts with the last saved ones)")
        return log

    def padmap_load(self, t):
        """The title's pad mapping, made live on the Pico (docs/pad-key-mapping-design-2026-11-28.md). A Pico
        without the padmap command (older firmware, e.g. a friend's system not yet updated) has no mappings:
        that reply is no failure, Play carries on."""
        cmd = f"padmap load {t['section']}/{t['entry']}"
        good, reply = self.pico.ok(cmd)
        if not good and any("unknown command" in l for l in reply):
            return [f"> {cmd}", "(this Pico has no pad mappings)"]
        return [f"> {cmd}"] + reply + ([] if good else ["(pad mapping not loaded)"])

    # ---------------------------------------------------------------- favourites (Pico ble2b50+: "fav")
    def favs(self):
        """The favourite titles as "<section>/<entry>", shared by every client on the Pico's card. A Pico without the
        fav command (older firmware, e.g. a friend's system not yet updated) has none: this launcher then keeps its
        own list in the system's favorites.json."""
        reply = self.pico.command("fav")
        if any("unknown command" in l for l in reply):
            return {"ok": True, "where": "local", "favs": load_json(sysdata.path("favorites.json"), [])}
        favs = [l[4:].strip() for l in reply if l.startswith("fav ")]
        # the whole list or nothing: it ends "OK <count>"; a reply cut short (the Pico's one telnet slot busy, a time-out)
        # or with console messages through it must not look like an emptier list (the page keeps the one it has)
        done = [l for l in reply if re.fullmatch(r"OK \d+", l.strip())]
        if not done or int(done[-1].split()[1]) != len(favs):
            return {"ok": False, "error": "the Pico's list of favourites did not arrive whole: try again"}
        return {"ok": True, "where": "pico", "favs": favs}

    def fav_set(self, section, key, on):
        title = self.padmap_title(section, key)
        good, reply = self.pico.ok(f"fav {'add' if on else 'remove'} {title}")
        if not good and any("unknown command" in l for l in reply):
            path = sysdata.path("favorites.json")
            favs = [f for f in load_json(path, []) if f != title] + ([title] if on else [])
            with open(path, "w", encoding="utf-8") as f:
                json.dump(favs, f, indent=1)
            good, reply = True, ["OK (kept on this PC: the Pico has no favourites)"]
        return {**self.favs(), "ok": good, "log": reply}

    # ---------------------------------------------------------------- pad mappings (the Controls page)
    def padmap_title(self, section, key):
        t = self.title(section, key)
        if "entry" not in t:
            raise ValueError("this title has no card entry number (web/esp32-ids.json)")
        return f"{section}/{t['entry']}"

    def padmap_state(self, section, key):
        """A title's saved mapping, read without making it live: {"2": {"cross": "51"}, "1": {...}}. A Pico
        without "padmap show" (older firmware) says "unknown command" (before ble2b35) or answers with the usage
        (ble2b35): supported false."""
        title = self.padmap_title(section, key)
        reply = self.pico.command(f"padmap show {title}")
        if any("unknown command" in l for l in reply) or (reply and reply[0].startswith("usage")):
            return {"ok": True, "supported": False}
        if any(l.startswith("ERROR") for l in reply):
            return {"ok": False, "error": " ".join(reply)}
        maps, live = {"1": {}, "2": {}}, False
        for l in reply:
            m = re.fullmatch(r"([12])\.(\w+)=(\w+)", l)
            if m:
                maps[m[1]][m[2]] = m[3]
            elif l.startswith("padmap: "):
                live = l.endswith("(live)")
        # the left stick's own inputs: only when this Pico's usage lists them (ble2b38 and later)
        stick = any(" lup " in f" {l} " for l in self.pico.command("padmap help") if "inputs" in l)
        return {"ok": True, "supported": True, "title": title, "live": live, "map": maps, "stick": stick}

    def padmap_edit(self, section, key, port, inp, target):
        """Map (target) or unmap (target None) one input of a title's saved mapping; inp None with no target clears
        the whole mapping. The Pico changes the file, and the live mapping too when that title is the live one."""
        title = self.padmap_title(section, key)
        if inp is None:
            if target is not None:
                raise ValueError("a target needs an input")
            return self.run([f"padmap clear {title}"])
        if str(port) not in ("1", "2") or inp not in PAD_INPUTS:
            raise ValueError("no such port or input")
        if target is None:
            return self.run([f"padmap clear {title} {port} {inp}"])
        if not re.fullmatch(r"[0-9a-f]{2}|up|down|left|right|fire|fire2", str(target)):
            raise ValueError("no such key or joystick action")
        return self.run([f"padmap set {title} {port} {inp} {target}"])

    def insert(self, section, key, disk, drive, protect=False):
        """One of a title's disks into a drive, no reset (the screens' disk picker). protect: write-protect the
        drives again (a game disk going back after saving to one of My disks)."""
        t = self.title(section, key)
        if not isinstance(disk, int) or not 0 <= disk < len(t.get("disks", [])):
            raise ValueError("no such disk")
        check_drive(drive)
        # protection first: AmigaDOS reads it as the disk goes in and keeps it (see protect() below)
        return self.run((["set P 1"] if protect else []) + [f"mount {drive} {t['disks'][disk]['path']}"])

    # ---------------------------------------------------------------- My disks, drives, write protection
    def disks_state(self):
        """What the Disks pages show, read from the Pico (the screens do the same: nothing is kept here)."""
        names, more = [], False
        for l in self.pico.command(f"ls {SAVED_DIR}"):
            if l == "OK" or l.startswith("OK "):
                more = " more" in l
            elif l.lower().endswith(".adf") and len(l) > 4 and not any(c in l for c in "/:"):
                names.append(l[:-4])
            elif l.startswith(("ERROR", "unknown")):
                raise ValueError("the Pico does not know 'ls' (older firmware?)")
        drives = {}
        for l in self.pico.command("drives"):
            m = re.match(r"(\d): (.*)$", l)
            if m:
                drives[int(m.group(1))] = "" if m.group(2) == "-" else m.group(2)
        opts = self.pico.options()
        return {"ok": True, "names": sorted(names, key=str.lower), "more": more,
                "drives": [drives.get(d, "") for d in range(4)], "count": opts.get("D", 1) + 1, "writable": opts.get("P") == 0}

    def mydisk(self, action, drive, name=""):
        check_drive(drive)
        if action == "eject":
            return self.run([f"eject {drive}"])
        name = " ".join(str(name).split())
        if not 1 <= len(name) <= 30 or any(c in name for c in '\\/:*?"<>|;') or name[0] == "." or name[-1] == ".":
            raise ValueError('a disk name is 1-30 characters, without \\ / : * ? " < > | ; or a dot at either end')
        steps = ([f"newdisk {name}"] if action == "new" else []) + ["set P 0", f"mount {drive} {SAVED_DIR}/{name}.adf"]
        return self.run(steps)

    def protect(self, writable):
        """Floppy write protection for all drives. AmigaDOS reads it when a disk is inserted and keeps it (a disk put in
        first and made writable after stayed "write protected" in Workbench, 2026-11-08), so the disks in DF0/DF1 are
        put in again after the change."""
        drives = {}
        for l in self.pico.command("drives"):
            m = re.match(r"(\d): (.*)$", l)
            if m and m.group(2) != "-":
                drives[int(m.group(1))] = m.group(2)
        return self.run([f"set P {0 if writable else 1}"] + [f"mount {d} {drives[d]}" for d in range(4) if d in drives])

    # ---------------------------------------------------------------- the machines and the drives (2026-12-13)
    MACHINE_KEYS = "TCKYXQZUVID"  # CPU, chipset, Kickstart, chip/slow/fast RAM, turbo, turbo data, video, IDE, drives

    def core_menu(self):
        """The core's options from the Pico's 'menu' (ble2b64 on): {id: {label, where, reset, values: [[v, label]]}}.
        Read once per Pico version. None from older firmware."""
        version = (self.pico.command("version") or [""])[0]
        if self.menu_cache and self.menu_cache[0] == version:
            return self.menu_cache[1]
        menu, ended = {}, False
        for l in self.pico.command("menu", on=("amiga",)):      # the exact-68000 core's has fewer choices
            if l == "end":
                ended = True
                continue
            f = l.split("\t")
            if len(f) == 5 and len(f[0]) == 1:
                vals = [[int(v), lab] for v, _, lab in (x.partition("=") for x in f[4].split("|")) if v.lstrip("-").isdigit()]
                menu[f[0]] = {"label": f[2].rstrip(":"), "where": f[1], "reset": f[3] == "1", "values": vals}
        menu = menu if ended and menu else None
        self.menu_cache = (version, menu)
        return menu

    def machines_state(self):
        menu = self.core_menu()
        used = {}
        for (sec, _), t in self.titles.items():
            p = self.profile_of(t)
            used[p] = used.get(p, 0) + 1
        opts = []
        if menu:
            for k in self.MACHINE_KEYS:
                if k in menu:
                    m = dict(menu[k], id=k)
                    if k == "K":                    # the card's own Kickstarts (slot 2 is 2.04 on Amiga-1, not 3.2)
                        m["values"] = [[int(v), n] for v, n in sorted(self.kickstarts.items(), key=lambda x: int(x[0]))]
                    if k == "I":                    # not set: off for floppy titles, on for hard-disk ones (play())
                        m["values"] = [[-1, "Automatic"]] + m["values"]
                    if k == "D":                    # not set: one per disk (drives_why())
                        m["label"] = "Floppy drives"
                        m["values"] = [[-1, "Auto (one per disk)"]] + m["values"]
                    opts.append(m)
        return {"ok": True, "menu": opts,
                "machines": [{"name": n, "values": d, "used": used.get(n, 0),
                              "core": self.cores.get(n, "amiga"), "exact": not self.not_exact(d)} for n, d in self.machines.items()],
                "exact_name": EXACT_NAME,
                "now": self.pico.options()}

    def machine_edit(self, action, name, values=None, copy_of=None, core=None):
        """set / add / remove a machine in system.json on the card (every launcher takes them from there).
        core: "a500", "amiga", or None = as it was (a copy: as its original)."""
        name = " ".join(str(name or "").split())
        menu = self.core_menu()
        sysj = self.card.system()
        defs, cores = dict(sysj.get("machines") or {}), dict(sysj.get("cores") or {})
        names = [n for n in (sysj.get("profiles") or list(defs)) if n in defs]
        if action == "remove":
            if name not in defs:
                raise ValueError(f"no machine called {name}")
            n = sum(1 for t in self.titles.values() if self.profile_of(t) == name)
            if n:
                raise ValueError(f"{n} title(s) use {name}: give them another machine first")
            defs.pop(name)
            cores.pop(name, None)
            names.remove(name)
        else:
            if action == "add":
                if not 1 <= len(name) <= 20 or any(c in name for c in '"\\/\t'):
                    raise ValueError("a machine name is 1-20 characters")
                if name in defs:
                    raise ValueError(f"there is already a machine called {name}")
                if copy_of not in defs:
                    raise ValueError("copy which machine?")
                d = dict(defs[copy_of])
                names.append(name)
            elif action == "set":
                if name not in defs:
                    raise ValueError(f"no machine called {name}")
                d = dict(defs[name])
            else:
                raise ValueError("no such action")
            for k, v in (values or {}).items():
                if k not in self.MACHINE_KEYS or not isinstance(v, int):
                    raise ValueError(f"{k}: not a machine setting")
                if k in "ID" and v == -1:
                    d.pop(k, None)
                    continue
                if k == "K" and str(v) not in self.kickstarts:
                    raise ValueError(f"no Kickstart in slot {v} on this card")
                if menu and k in menu and k != "K" and v not in [x[0] for x in menu[k]["values"]]:
                    raise ValueError(f"{menu[k]['label']}: no such value {v}")
                d[k] = v
            if (core or cores.get(copy_of if action == "add" else name)) == EXACT:
                why = self.not_exact(d)
                if why:
                    raise ValueError(f"{name} can't run on the {MACHINES[EXACT]} core: {why}")
                cores[name] = EXACT
            else:
                cores.pop(name, None)
            defs[name] = d
        new = dict(sysj, profiles=names, machines={n: defs[n] for n in names}, cores=cores)
        if not cores:
            del new["cores"]
        self.card.put_system(new, say=lambda *a: None)
        self.reload_catalog()
        return {"ok": True, "log": [f"{action} {name}: done (on the card; every launcher takes it from there)"]}

    # ---------------------------------------------------------------- WiFi and controllers
    def wifi_state(self):
        status = {"connected": False, "text": ""}
        for l in self.pico.command("wifi status"):
            if l.startswith("connected:"):
                rest = l[10:].strip()
                m = re.search(r"\s(-?\d+) dBm$", rest)
                if m:
                    status["rssi"] = int(m.group(1))
                    rest = rest[:m.start()].strip()
                ssid, _, ip = rest.rpartition(" ")
                status.update(connected=True, ssid=ssid.strip() or ip, ip=ip if ssid else "", text=l)
            elif l.startswith("not connected"):
                status["text"] = l
        saved = []
        for l in self.pico.command("wifi list"):
            m = re.match(r"(\d+)(\*?)\s+(.*)$", l)
            if m:
                name, nopw = m.group(3).strip(), False
                if name.endswith("(no password)"):
                    name, nopw = name[:-13].strip(), True
                saved.append({"ssid": name, "connected": bool(m.group(2)), "no_password": nopw})
        return {"ok": True, "status": status, "saved": saved}

    def wifi_scan(self):
        found = []
        for l in self.pico.command("wifi scan", timeout=25):
            i = l.find(" dBm")
            if len(l) <= 32 or i < 32:
                continue
            m = re.search(r"ch\s*(\d+)\s*(.*)$", l[i:])
            if not m:
                continue
            sec, saved = m.group(2).strip(), False
            if sec.endswith("[saved]"):
                sec, saved = sec[:-7].strip(), True
            found.append({"ssid": l[:32].strip(), "rssi": int(l[32:i]), "channel": int(m.group(1)),
                          "security": sec, "saved": saved})
        return {"ok": True, "found": [f for f in found if f["ssid"]]}

    def wifi_do(self, action, ssid="", password=""):
        if action == "connect":
            cmd = "wifi connect" + (" " + quote(ssid) if ssid else "")
        elif action == "forget":
            cmd = "wifi forget " + quote(ssid)
        elif action == "join":
            if not 8 <= len(password) <= 63:
                raise ValueError("a WiFi password is 8 to 63 characters")
            cmd = f"wifi join {quote(ssid)} {quote(password)}"
        else:
            raise ValueError("no such WiFi action")
        # a join tries a network that does not answer three times, 25 s each, then goes back to the old one
        result = self.run([cmd], timeout=130)
        if action == "join":                           # never show the password in the log
            result["log"] = [l.replace(quote(password), '"********"') for l in result["log"]]
        return result

    def pads_state(self):
        pads, scanning = [], False
        for l in self.pico.command("bt list"):
            if l == "scanning":
                scanning = True
            parts = l.split(None, 7)
            if len(parts) >= 7 and parts[0] == "pad":
                pads.append({"id": parts[1], "bluetooth": parts[2] == "bt", "address": parts[3],
                             "battery": None if parts[4] == "-" else int(parts[4]), "power": int(parts[5]),
                             "connected": parts[6] == "connected", "name": parts[7] if len(parts) > 7 else ""})
        return {"ok": True, "pads": pads, "scanning": scanning}


def my_disk_name(n):
    """A My disks name as the Pico makes them (1-30 characters, no path)."""
    return 1 <= len(n) <= 30 and not any(c in n for c in '/\\:"')


def check_drive(drive):
    if not isinstance(drive, int) or not 0 <= drive < 4:
        raise ValueError("no such drive")




class Handler(BaseHTTPRequestHandler):
    launcher = None
    adder = None

    def _send(self, code, body, ctype="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _pico_get(self, fn):
        try:
            return self._send(200, fn())
        except Exception as e:
            return self._send(200, {"ok": False, "error": f"Pico: {e}"})
        finally:
            self.launcher.pico.close()             # free the Pico's single telnet slot

    def do_GET(self):
        url = urllib.parse.urlparse(self.path)
        q = dict(urllib.parse.parse_qsl(url.query))
        l = self.launcher
        if url.path == "/":
            with open(os.path.join(HERE, "index.html"), "rb") as f:
                return self._send(200, f.read(), "text/html; charset=utf-8")
        if url.path == "/api/sections":
            return self._send(200, l.sections_json)
        if url.path == "/api/title":                   # everything about one title, for its page
            t = l.titles.get((q.get("section"), q.get("key")))
            if not t:
                return self._send(404, {"error": "no such title"})
            return self._send(200, {**t, "profile_now": l.profile_of(t), "drives_now": l.drives_of(t), "drives_why": l.drives_why(t)[1],
                                    "plan_now": l.plan_of(t), "plan_own": "plan" in t,
                                    "drives_default": l.drives_of({k: v for k, v in t.items() if k != "drives"}), "overridden": t["key"] in l.overrides,
                                    "can_revert": addtitle.Adder.can_revert(t["section"], t.get("entry"))})
        if url.path.startswith("/lib/media/") and l.card:
            # a picture from the title list on the card (kept here once fetched)
            rel = urllib.parse.unquote(url.path)[len("/lib/"):]
            ctype = {".jpg": "image/jpeg", ".jpeg": "image/jpeg", ".png": "image/png"}.get(os.path.splitext(rel)[1].lower())
            try:
                p = l.card.media(rel) if ctype else None
            except pictures.Pending:
                return self._send(503, {"error": "on its way"})         # the page asks again
            if p:
                with open(p, "rb") as f:
                    return self._send(200, f.read(), ctype)
            return self._send(404, {"error": "not found"})
        if url.path.startswith("/media/"):
            # only pictures inside web/media, never anything above it
            rel = urllib.parse.unquote(url.path).lstrip("/")
            target = os.path.realpath(paths.amiga(rel))
            roots = [os.path.realpath(os.path.join(d, "media")) + os.sep for d in (paths.AMIGA_DATA, paths.AMIGA_WEB)]
            ctype = {".jpg": "image/jpeg", ".jpeg": "image/jpeg", ".png": "image/png"}.get(os.path.splitext(target)[1].lower())
            if ctype and target.startswith(tuple(roots)) and os.path.isfile(target):
                with open(target, "rb") as f:
                    return self._send(200, f.read(), ctype)
            return self._send(404, {"error": "not found"})
        if url.path == "/api/addjob":
            return self._send(200, self.adder.status())
        if url.path == "/api/libgen":                  # the list's version only (the page asks every 5 s): no telnet
            if l.card and l.card.check(every=4):
                l.reload_catalog()
            return self._send(200, {"lib_gen": l.lib_gen})
        if url.path == "/api/state":
            if l.card and l.card.check():           # another device changed the list: the page reloads it
                l.reload_catalog()
            def state():
                m = l.pico.running()
                if m not in AMIGAS:                 # nothing else to ask: its settings are another machine's
                    return {"connected": True, "machine": MACHINES[m], "lib_gen": l.lib_gen}
                return {"connected": True, "version": l.pico.command("version"), "options": l.pico.options(),
                        "lib_gen": l.lib_gen}
            try:
                return self._send(200, state())
            except Exception as e:
                return self._send(200, {"connected": False, "error": str(e), "lib_gen": l.lib_gen})
            finally:
                l.pico.close()
        if url.path == "/api/disks":
            return self._pico_get(l.disks_state)
        if url.path == "/api/wifi":
            return self._pico_get(l.wifi_state)
        if url.path == "/api/pads":
            return self._pico_get(l.pads_state)
        if url.path == "/api/whdpack/state":
            return self._pico_get(lambda: l.whdpack_state(q.get("section"), q.get("key")))
        if url.path == "/api/whdupdate/state":
            return self._pico_get(lambda: l.whd_update_state(q.get("section"), q.get("key")))
        if url.path == "/api/padmap":
            return self._pico_get(lambda: l.padmap_state(q.get("section"), q.get("key")))
        if url.path == "/api/machines":
            return self._pico_get(l.machines_state)
        if url.path == "/api/favs":
            return self._pico_get(l.favs)
        if url.path == "/api/addjob":
            return self._send(200, {"state": "idle", "log": [], "screens": {}, "added": {}})
        self._send(404, {"error": "not found"})

    def _start(self, p, req):
        """The jobs that start the Amiga with something: the board changes to it first when an Acorn runs."""
        l = self.launcher
        section, key, launch = req.get("section"), req.get("key"), req.get("launch", 0)
        if p != "/api/whdpack/install":             # (that one can be for a game not in the list yet)
            t = l.title(section, key)               # an unknown title must not cost the running machine
            if "unsupported" in t:
                return {"ok": False, "log": [t["unsupported"]]}
        if not l.pico.job.acquire(blocking=False):
            return {"ok": False, "log": ["the board is still busy with the last request"]}
        try:
            log = []
            l.pico.switch(l.core_of(t) if p == "/api/play" else "amiga", log.append)
            if p == "/api/play":
                r = l.play(section, key)
            elif p == "/api/playwhd":
                r = l.play_whd(section, key, launch)
            elif p == "/api/whdupdate":
                r = l.whd_update(section, key, launch)
            else:
                r = l.whdpack_install(section, key)
            return {**r, "log": log + r.get("log", [])}
        finally:
            l.pico.job.release()

    def do_POST(self):
        try:
            # another web site's page can't send this type without asking first, so it can't change the card here
            if self.headers.get("Content-Type", "").split(";")[0] != "application/json":
                return self._send(415, {"ok": False, "log": ["JSON only"]})
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
            l = self.launcher
            p = self.path
            if p in STARTS_AMIGA:
                return self._send(200, self._start(p, req))
            if p == "/api/addjob":                  # in the background: the page polls GET /api/addjob
                result = self.adder.start(req)
            elif p == "/api/addjob/remove":
                result = self.adder.remove(req)
            elif p == "/api/addjob/revert":
                result = self.adder.revert(req)
            elif p == "/api/whdcheck":
                result = l.whd_check()
            elif p == "/api/whdpack/find":
                result = l.whdpack_find(req.get("text", ""))
            elif p == "/api/whdpack/prepare":
                result = l.whdpack_prepare(req.get("section"), req.get("key"), req.get("path"), req.get("name"),
                                           req.get("data"))
            elif p == "/api/insert":
                result = l.insert(req.get("section"), req.get("key"), req.get("disk"), req.get("drive", 0),
                                  bool(req.get("protect")))
            elif p == "/api/eject":
                check_drive(req.get("drive", 0))
                result = l.run([f"eject {req.get('drive', 0)}"])
            elif p == "/api/reset":
                result = l.run(["reset"])
            elif p == "/api/titleplan":
                result = l.set_title_plan(req.get("section"), req.get("key"), req.get("plan"))
            elif p == "/api/titledrives":
                result = l.set_title_drives(req.get("section"), req.get("key"), req.get("drives"))
            elif p == "/api/profile":
                result = l.set_profile(req.get("section"), req.get("key"), req.get("profile"))
            elif p == "/api/mydisk":
                result = l.mydisk(req.get("action"), req.get("drive", 0), req.get("name", ""))
            elif p == "/api/protect":
                result = l.protect(bool(req.get("writable")))
            elif p == "/api/wifi/scan":
                result = l.wifi_scan()
            elif p == "/api/wifi":
                result = l.wifi_do(req.get("action"), req.get("ssid", ""), req.get("password", ""))
            elif p == "/api/fav":
                try:
                    result = l.fav_set(req.get("section"), req.get("key"), bool(req.get("on")))
                finally:
                    l.pico.close()
            elif p == "/api/padmap":
                result = l.padmap_edit(req.get("section"), req.get("key"), req.get("port"), req.get("input"),
                                       req.get("target"))
            elif p == "/api/machines":
                result = l.machine_edit(req.get("action"), req.get("name"), req.get("values"), req.get("copy_of"), req.get("core"))
            elif p == "/api/pads/scan":
                result = l.run(["bt scan"])
            elif p == "/api/pads/disconnect":
                if not re.fullmatch(r"[bu]\d+", str(req.get("id", ""))):
                    raise ValueError("no such controller")
                result = l.run([f"bt disconnect {req['id']}"])
            else:
                return self._send(404, {"error": "not found"})
            self._send(200, result)
        except ValueError as e:
            self._send(400, {"ok": False, "log": [str(e)]})
        except Exception as e:
            self._send(502, {"ok": False, "log": [f"Pico: {e}"]})
        finally:
            self.launcher.pico.close()         # free the Pico's single telnet slot

    def log_message(self, fmt, *args):
        pass
