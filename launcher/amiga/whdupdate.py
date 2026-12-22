"""Updating a game's WHDLoad slave on games.hdf without taking the card out.

Neither the Pico nor FTP can change a file inside PFS3, so the Amiga does the copy. The update floppy is an OFS disk
with the volume name of the launch floppy (WHDLAUNCH, tools/whdlaunch.py), so the lines already in S:User-Startup
("Execute WHDLAUNCH:launch") run it at boot. Its "launch" script keeps the old slave once as <slave>.old, copies the
new slave and ReadMe from the disk into the game's drawer on DH1, says so, then starts the game as Play WHDLoad does.
Booting it again does the same again (harmless); the next Play puts the normal launch floppy back in DF0.

Done marker (docs/whdupdate-done-2026-12-03.md): after the copy the script writes a file "done" onto the floppy itself
(it goes in write-enabled), so any client can see the update really finished by reading the floppy's root block
(block 880) from the card by FTP: "done" has its own hash slot there. A file "reports" is put on at build time: a
floppy without it is older and cannot say. Remaking the floppy (a newer slave) clears the marker.

New slaves come from the official install archives (http://archive.whdload.de/, WHDIGames*.lzh, slaves and readmes
only, no game data), unpacked under SNAPSHOT. A slave is only offered when its data folder (ws_CurrentDir) is the same
as the installed one's, so the game's files on games.hdf still fit it.

  python tools/whdupdate.py M/Menace out.adf      (an update floppy, for testing in WinUAE)
"""
import functools
import glob
import json
import os
import re
import sys

from . import whdlaunch
from . import whdslave

from .. import paths

ROOT = paths.AMIGA_REPO


def _latest():
    """The newest unpacked snapshot: sd-staging/whdload-installs-<date>/inner (tools/refresh_whdload_installs.py)."""
    found = sorted(glob.glob(os.path.join(ROOT, "sd-staging", "whdload-installs-*", "inner")))
    return found[-1] if found else os.path.join(ROOT, "sd-staging", "whdload-installs-none", "inner")


SNAPSHOT = os.environ.get("WHDLOAD_SNAPSHOT") or _latest()
SNAPSHOT_DATE = os.path.basename(os.path.dirname(SNAPSHOT)).replace("whdload-installs-", "")
CARD_PATH = "Launcher/whdupdate.adf"     # on the Tang's card; never the launch floppy (its blocks are fixed)


ROOT_BLOCK = 880                         # an 880 KB floppy's root block (its offset on the card: 880 * 512)
DONE_FILE = "done"                       # written by the Amiga when the copy worked
REPORTS_FILE = "reports"                 # written at build: this floppy records "done"


def amiga_hash(name):
    """The root block's hash slot of a file name (OFS, not international mode)."""
    h = len(name)
    for c in name.upper():
        h = (h * 13 + ord(c)) & 0x7FF
    return h % 72


# one read of the root block tells: every name on the floppy's root needs its own slot
assert len({amiga_hash(n) for n in ("launch", "new", DONE_FILE, REPORTS_FILE)}) == 4


def done_state(root):
    """From an update floppy's root block (512 bytes at ROOT_BLOCK): True = the Amiga finished the update, False = not
    (yet), None = cannot tell (not a root block, or a floppy made before the marker)."""
    import struct
    if len(root) < 512 or struct.unpack(">I", root[0:4])[0] != 2 or struct.unpack(">i", root[508:512])[0] != 1:
        return None
    slot = lambda n: struct.unpack(">I", root[24 + 4 * amiga_hash(n):28 + 4 * amiga_hash(n)])[0]
    if not slot(REPORTS_FILE):
        return None
    return bool(slot(DONE_FILE))


def card_done_state(host, path, command=None):
    """The done marker of an update floppy on a Tang's card: True / False / None (unknown, as done_state). command(line)
    -> reply lines, if given, asks the Pico (whddone, ble2b39+); an older Pico, or no command: one FTP read of the
    floppy's root block (REST + RETR, cut off after 512 bytes)."""
    if command:
        reply = " ".join(command(f'whddone "{path}"'))
        if "whddone: not done" in reply:
            return False
        if "whddone: done" in reply:
            return True
        if "whddone: unknown" in reply:
            return None
        if "unknown command" not in reply:
            raise ValueError(reply or "no reply to whddone")
    import ftplib
    from . import ftp_put
    if ftp_put.guard:
        ftp_put.guard()
    f = ftplib.FTP(host, timeout=15)
    try:
        f.login("retronano", "retronano")
        f.voidcmd("TYPE I")
        conn = f.transfercmd(f"RETR {path}", rest=ROOT_BLOCK * 512)
        data = b""
        try:
            while len(data) < 512:
                chunk = conn.recv(512 - len(data))
                if not chunk:
                    break
                data += chunk
        finally:
            conn.close()
        try:
            f.voidresp()                         # 426 after the cut: expected
        except ftplib.all_errors:
            pass
    finally:
        try:
            f.quit()
        except ftplib.all_errors:
            f.close()
    return done_state(data)


def disk_path(section, entry):
    """A screen's update floppy for one title, made in advance (tools/build_whdupdate_disks.py)."""
    return f"Launcher/whdupdate/{section}-{int(entry):04d}.adf"
XDFTOOL = (os.path.join(ROOT, "toolchain", "amitools-venv", "Scripts", "xdftool.exe") if os.name == "nt"
           else os.path.join(ROOT, "toolchain", "amitools-venv", "bin", "xdftool"))


@functools.lru_cache(maxsize=1)
def _packages():
    """Package folder name (lower case) -> its path in the snapshot."""
    if not os.path.isdir(SNAPSHOT):
        return {}
    return {n.lower(): os.path.join(SNAPSHOT, n) for n in os.listdir(SNAPSHOT)}


def _slaves(pkg_dir):
    """{file name lower case: path} of the slaves in an unpacked install (they sit one folder down)."""
    out = {}
    for base, dirs, files in os.walk(pkg_dir):
        if base[len(pkg_dir):].count(os.sep) > 1:
            continue
        for f in files:
            if f.lower().endswith(".slave"):
                out.setdefault(f.lower(), os.path.join(base, f))
    return out


def _parse(release):
    """("Version 1.5a (05.06.2017)") -> ((1, 5), "a", 2017); parts not found are None."""
    m = re.search(r"version\s+(\d+(?:\.\d+)*)([a-z]?)", release or "", re.I)
    y = re.search(r"(?<!\d)(19[89]\d|20[0-4]\d)(?!\d)", release or "")
    if not y:   # a two-digit year at the end of a date: "28-sep-03"
        y2 = re.search(r"\d{1,2}[-./][a-zà-ÿ]{3,5}\.?[-./](\d\d)(?!\d)", release or "", re.I)
        y = y2 and (int(y2.group(1)) + (1900 if int(y2.group(1)) > 80 else 2000))
    else:
        y = int(y.group(1))
    return (tuple(int(x) for x in m.group(1).split(".")) if m else None, m.group(2).lower() if m else "", y)


def newer(old, new):
    """Is the release line `new` later than `old`? True, False, or None when it cannot be told. The 2017 collection
    on games.hdf has some slaves newer than the official installs, so a different file is not always an update."""
    ov, os_, oy = _parse(old)
    nv, ns, ny = _parse(new)
    if nv is None:
        return None if ov is None else False
    if ov is None:
        return True                     # the installed slave has no version line: from before WHDLoad 10 (1999)
    if (nv, ns) != (ov, os_):
        return (nv, ns) > (ov, os_)
    return ny > oy if ny and oy and ny != oy else None


def find(pkg, installed=None):
    """The updates for one package of web/whdload-index.json: [{slave, src, readme, from, to, ok, why}], one per
    slave whose snapshot copy differs from the installed one. installed: {"<dir>/<slave>": sha256} for slaves
    already updated on this system (web/systems/<host>/whdload-updated.json), else the index's hash counts."""
    installed = installed or {}
    pdir = _packages().get(pkg["title"].lower())
    if not pdir:
        return []
    new = _slaves(pdir)
    ours = pkg.get("slaves", {})
    out = []
    for name, cur in ours.items():
        src = new.get(name.lower())
        if not src and len(ours) == 1 and len(new) == 1:   # renamed in the newer install: the only slave either side
            src = next(iter(new.values()))
        if not src:
            continue
        with open(src, "rb") as f:
            i = whdslave.info(f.read())
        sha = installed.get(f"{pkg['dir']}/{name}", cur["sha256"])
        if i["sha256"] == sha:
            continue
        rel = whdslave.release(i)
        later = newer(cur["release"], rel)
        if later is False:
            continue                    # the installed one is newer than the official install: nothing to offer
        why = ""
        if i["current_dir"].lower() != cur["current_dir"].lower():
            why = (f"the new slave wants its data in '{i['current_dir'] or '(the drawer)'}', "
                   f"the installed one in '{cur['current_dir'] or '(the drawer)'}'")
        elif later is None:
            why = "cannot tell from the version lines which one is newer"
        readme = os.path.join(os.path.dirname(src), "ReadMe")
        out.append({"slave": name, "src": src, "readme": readme if os.path.exists(readme) else None,
                    "sha256": i["sha256"], "from": cur["release"] or "older version", "to": rel or "?",
                    "ok": not why, "why": why})
    return out


def script(directory, updates, start=None):
    """The update floppy's "launch" script. start: (slave, args) to run afterwards, or None."""
    q = lambda s: '"' + s + '"'
    lines = ["; NanoMig: WHDLoad slave update, made by the web launcher (tools/whdupdate.py)", "FailAt 21",
             f"cd {q('DH1:' + directory)}", f"Echo {q('Updating the WHDLoad slave in DH1:' + directory + ' ...')}"]
    for u in updates:
        s = u["slave"]
        lines += [f"If NOT EXISTS {q(s + '.old')}", f"  Copy {q(s)} {q(s + '.old')} CLONE QUIET", "EndIf",
                  f"Copy {q('WHDLAUNCH:new/' + s)} {q(s)} CLONE QUIET",
                  "If WARN", f"  Echo {q('*** ' + s + ' could not be copied: the update did not work ***')}",
                  f"  Echo {q('(the old slave is ' + s + '.old)')}", "  Wait 60", "  Quit", "EndIf",
                  f"Echo {q(s + ': ' + u['from'] + ' -> ' + u['to'])}"]
    if any(u.get("readme") for u in updates):
        lines.append('Copy "WHDLAUNCH:new/ReadMe" "ReadMe" QUIET')
    # the done marker on the floppy itself (written before the Wait, so AmigaDOS has put it on the disk before
    # WHDLoad takes the machine over); a write-protected floppy just leaves it out
    done = "; ".join(f"{u['slave']}: {u['from']} -> {u['to']}" for u in updates).replace('"', "'")
    lines.append(f'Echo >{whdlaunch.VOLUME}:{DONE_FILE} {q(done)}')
    lines += ['Echo "Done. The old slave is kept as .old in the drawer."', "Wait 4"]
    if start:
        lines.append(f"WHDLoad SLAVE={q(start[0])}" + "".join(" " + a for a in start[1]))
    return ("\n".join(lines) + "\n").encode("latin-1", "replace")


def disk(directory, updates, start=None):
    """The update floppy as bytes (tools/ofs.py, the same writer the phones use)."""
    from . import ofs
    files = [("launch", script(directory, updates, start)),
             (REPORTS_FILE, b"This floppy records a finished update in the file 'done' (tools/whdupdate.py).\n")]
    for u in updates:
        files.append(("new/" + u["slave"], u["data"] if "data" in u else open(u["src"], "rb").read()))
    readme = next((u for u in updates if u.get("readme")), None)
    if readme:
        files.append(("new/ReadMe", readme["readme_data"] if "readme_data" in readme else open(readme["readme"], "rb").read()))
    return ofs.make(whdlaunch.VOLUME, files)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    index = json.load(open(os.path.join(ROOT, "web", "whdload-index.json"), encoding="utf-8"))
    pkg = next((p for p in index if p["dir"].lower() == sys.argv[1].lower()), None)
    if not pkg:
        sys.exit(f"{sys.argv[1]}: not in web/whdload-index.json")
    ups = find(pkg)
    for u in ups:
        print(f"{u['slave']}: {u['from']} -> {u['to']}" + ("" if u["ok"] else f"  NOT OFFERED: {u['why']}"))
    ups = [u for u in ups if u["ok"]]
    if not ups:
        sys.exit("nothing to update")
    x = pkg["launch"][0]
    with open(sys.argv[2], "wb") as f:
        f.write(disk(pkg["dir"], ups, (x["slave"], x["args"])))
    print("wrote", sys.argv[2])
