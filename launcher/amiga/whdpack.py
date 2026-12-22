"""Adding a WHDLoad game from a ready-made pack (Part B, stage 1: docs/whdload-add-game-design-2026-12-11.md).

A pack is a .lha with the whole installed game: one drawer (slave, icons, data already imaged) and its icon, as
Retroplay's packs are. This module:
  - reads a pack (read): its drawer, slaves (release, sha256, data folder), WHDLoad icons and their start options;
  - finds packs on ftp.grandis.nu (grandis_find, grandis_get);
  - makes the install floppy (disk): the Amiga, booted into the Networking Workbench with it in DF0, fetches the
    pack from the Pico over PPP, checks it (size + CRC32), unpacks it into Games:<letter>/ with LhA, checks every
    file, writes the result to the floppy's "done" file and starts the game;
  - reads the result back (result) and makes the title's whd block (whd_block).

The Amiga tools on the floppy: crc (tools/amiga/crc.c, built here and committed as tools/amiga/crc) and LhA 2.15
("LhA Freeware Version", Aminet util/arc/lha_68k.lha; downloaded once into sd-staging/amiga-tools/, not committed).

  python tools/whdpack.py <pack.lha>             what the pack holds and the whd block it would give
  python tools/whdpack.py --find <name>          packs on grandis whose name contains <name>
"""
import ftplib
import io
import os
import re
import sys
import urllib.request
import zlib

from . import amiga_icon
from . import lha
from . import ofs
from . import whdlaunch
from . import whdslave
from . import whdupdate

from .. import paths

ROOT = paths.AMIGA_REPO
CRC_TOOL = os.path.join(ROOT, "tools", "amiga", "crc")
CACHE = os.path.join(paths.AMIGA_DATA, "amiga-tools")
LHA_URL = "https://aminet.net/util/arc/lha_68k.lha"
LHA_MEMBER = "lha_68k"

PPP_ADDR = "192.168.253.1"                       # the Pico, as the Amiga sees it over PPP
CARD_DIR = "Launcher/whdinstall"
CARD_PACK = CARD_DIR + "/pack.lha"               # the pack being installed (one at a time)
CARD_FLOPPY = CARD_DIR + "/install.adf"          # its install floppy
AMIGA_PACK = "Games:whdinstall.lha"              # where the Amiga puts the pack before unpacking (not RAM: too small)
DONE_FILE = whdupdate.DONE_FILE                  # "done": "OK" or "FAILED <why>", written by the Amiga
CHECK_LOG = "check.log"                          # crc -c's output when the unpacked files did not check out

GRANDIS = "ftp.grandis.nu"
GRANDIS_DIR = "/Retroplay WHDLoad Packs/Commodore_Amiga_-_WHDLoad_-_Games"

# the floppy's root names; "done" must have a hash slot of its own (whdupdate.done_state reads only that slot)
ROOT_NAMES = ("launch", whdupdate.REPORTS_FILE, "crc", "lha", "files.crc", DONE_FILE, CHECK_LOG)
assert len({whdupdate.amiga_hash(n) for n in ROOT_NAMES}) == len(ROOT_NAMES)


class Error(ValueError):
    pass


# ---------------------------------------------------------------------------------------------- reading a pack
def package_name(filename):
    """whdload.de's package name from a Retroplay file name: Xenon2_v1.13_2Disk_0297.lha -> Xenon2."""
    base = os.path.basename(filename)
    base = re.sub(r"\.lha$", "", base, flags=re.I)
    return re.split(r"_v\d", base)[0]


def read(archive, filename=""):
    """What a pack holds: {name, drawer, files {path: bytes}, slaves {name: {release, sha256, dir}},
    launch [{label, slave, args}], aga, size}. Raises Error if it is not a WHDLoad pack of one drawer."""
    try:
        files = lha.unpack(archive)
    except lha.Error as e:
        raise Error(f"cannot unpack: {e}")
    tops = {p.split("/")[0] for p in files if "/" in p}
    if len(tops) != 1:
        raise Error(f"a pack should hold one drawer, this one has {len(tops)}: {', '.join(sorted(tops)) or 'none'}")
    drawer = tops.pop()
    loose = [p for p in files if "/" not in p and p.lower() != drawer.lower() + ".info"]
    if loose:
        raise Error(f"files outside the drawer: {', '.join(loose[:5])}")
    inside = {p[len(drawer) + 1:]: d for p, d in files.items() if p.startswith(drawer + "/")}
    slave_names = {n.lower(): n for n in inside if "/" not in n and n.lower().endswith(".slave")}
    if not slave_names:
        raise Error("no .slave in the drawer: not a WHDLoad pack")
    slaves = {}
    for n in slave_names.values():
        try:
            i = whdslave.info(inside[n])
        except ValueError as e:
            raise Error(f"{n}: {e}")
        slaves[n] = {"release": whdslave.release(i), "sha256": i["sha256"], "dir": i["current_dir"]}
    launch = []
    for n in sorted(inside):
        if "/" in n or not n.lower().endswith(".info"):
            continue
        icon = amiga_icon.read(inside[n])
        if not icon or not icon[0] or "whdload" not in icon[0].lower():
            continue
        tts = icon[1]
        slave = next((t.split("=", 1)[1].strip() for t in tts if t.upper().startswith("SLAVE=")), None)
        if slave and slave.lower() in slave_names:
            launch.append({"label": n[:-5], "slave": slave_names[slave.lower()], "args": amiga_icon.whdload_args(tts)})
    if not launch:
        raise Error("no WHDLoad icon in the drawer names one of its slaves")
    name = package_name(filename) if filename else drawer
    aga = bool(re.search(r"(^|_)AGA(_|$)", os.path.basename(filename or ""), re.I)) or "AGA" in drawer.upper()
    return {"name": name, "drawer": drawer, "files": files, "slaves": slaves, "launch": launch, "aga": aga,
            "size": len(archive), "crc": zlib.crc32(archive), "data_size": sum(len(d) for d in files.values())}


def letter_of(title):
    """The folder on games.hdf a title goes in (as tools/build_hdd.py does it)."""
    c = (title or "?")[0].upper()
    return c if c.isalpha() else "0"


def whd_block(pack, letter):
    """The title's whd block for this pack installed in DH1:<letter>/<drawer>."""
    d = f"{letter}/{pack['drawer']}"
    return {"title": pack["name"], "dir": d, "aga": pack["aga"],
            "launch": [{"label": x["label"], "slave": x["slave"], "args": x["args"],
                        "command": whdlaunch.pico_command(f"DH1:{d}", x["slave"], x["args"])} for x in pack["launch"]],
            "slaves": pack["slaves"]}


# ---------------------------------------------------------------------------------------------- grandis
def _grandis():
    f = ftplib.FTP(GRANDIS, timeout=30)
    f.login("ftp", "amiga")
    f.encoding = "latin-1"
    return f


def grandis_find(text):
    """[(path, size)] of packs on grandis whose name contains text (case ignored), in its letter folder."""
    words = [w for w in re.split(r"\W+", text.lower()) if w]
    if not words:
        return []
    letter = letter_of(text)
    folder = f"{GRANDIS_DIR}/{letter}"            # A..Z, and "0" for the titles that start with a digit
    f = _grandis()
    try:
        f.cwd(folder)                     # the folder names hold [ ] etc.: change into it, then list it plainly
        out = []
        for name, facts in f.mlsd():
            if facts.get("type") == "file" and name.lower().endswith(".lha") and all(w in name.lower() for w in words):
                out.append((f"{folder}/{name}", int(facts.get("size", 0))))
        return sorted(out)
    except ftplib.error_perm:
        lines = []
        f.retrlines("LIST", lines.append)
        out = []
        for line in lines:
            parts = line.split(None, 8)
            if len(parts) == 9 and parts[8].lower().endswith(".lha") and all(w in parts[8].lower() for w in words):
                out.append((f"{folder}/{parts[8]}", int(parts[4])))
        return sorted(out)
    finally:
        try:
            f.quit()
        except ftplib.all_errors:
            f.close()


def grandis_get(path):
    """A pack's bytes from grandis."""
    folder, _, name = path.rpartition("/")
    f = _grandis()
    try:
        f.cwd(folder)
        buf = io.BytesIO()
        f.retrbinary(f"RETR {name}", buf.write)
        return buf.getvalue()
    finally:
        try:
            f.quit()
        except ftplib.all_errors:
            f.close()


# ---------------------------------------------------------------------------------------------- the install floppy
def lha_tool():
    """LhA for the floppy: from sd-staging/amiga-tools/, downloaded from Aminet the first time."""
    p = os.path.join(CACHE, LHA_MEMBER)
    if not os.path.exists(p):
        os.makedirs(CACHE, exist_ok=True)
        req = urllib.request.Request(LHA_URL, headers={"User-Agent": "nanomig-launcher"})
        archive = urllib.request.urlopen(req, timeout=60).read()
        data = lha.unpack(archive).get(LHA_MEMBER)
        if not data:
            raise Error(f"{LHA_URL} has no {LHA_MEMBER}")
        with open(p, "wb") as f:
            f.write(data)
    return open(p, "rb").read()


def crc_list(pack, letter):
    """files.crc: every unpacked file as 'crc32 size Games:<letter>/<path>' (tools/amiga/crc.c -c)."""
    lines = [f"{zlib.crc32(d):08x} {len(d)} Games:{letter}/{p}" for p, d in sorted(pack["files"].items())]
    return ("\n".join(lines) + "\n").encode("latin-1", "replace")


def script(pack, letter, title, start=True):
    """The install floppy's launch script (run by S:User-Startup, as the update floppies are)."""
    q = lambda s: '"' + s.replace('"', "'") + '"'
    target = f"Games:{letter}/{pack['drawer']}"
    done = lambda text: f"Echo >WHDLAUNCH:{DONE_FILE} {q(text)}"
    pack_line = f"{pack['crc']:08x} {pack['size']} {AMIGA_PACK}"
    lines = [
        "; NanoMig: add a WHDLoad game, made by the web launcher (tools/whdpack.py)", "FailAt 21",
        f"Echo {q('Adding ' + title + ' (WHDLoad) as ' + target)}",
        'Echo "Waiting for the network..."',
        "Set n 0", "Lab waitnet",
        f"ping -c 1 {PPP_ADDR} >NIL:",
        "If VAL $RC GT 0",
        "  Set n `Eval $n + 1`",
        "  If VAL $n GT 90", "    " + done("FAILED no network after 90 s"), "    Skip fail", "  EndIf",
        "  Wait 1", "  Skip waitnet BACK",
        "EndIf",
        f"If EXISTS {q(target)}", "  " + done(f"FAILED {target} is already there"), "  Skip fail", "EndIf",
        f"Echo {q('Fetching the pack (' + str(pack['size'] // 1024) + ' KB, about ' + str(max(1, pack['size'] // 9000 // 60)) + ' min)...')}",
        f"Delete >NIL: {AMIGA_PACK} QUIET",
        f"wget -nv --tries=3 --timeout=60 -o RAM:wget.log -O {AMIGA_PACK} ftp://{PPP_ADDR}/{CARD_PACK}",
        f"Echo >RAM:pack.crc {q(pack_line)}",
        "WHDLAUNCH:crc -c RAM:pack.crc",
        "If WARN", "  " + done("FAILED the pack did not arrive whole"), "  Skip cleanup", "EndIf",
        f"If NOT EXISTS Games:{letter}", f"  MakeDir Games:{letter}", "EndIf",
        'Echo "Unpacking..."',
        f"WHDLAUNCH:lha -N -m -q x {AMIGA_PACK} Games:{letter}/",
        "If WARN", "  " + done("FAILED LhA could not unpack it (disk full?)"), "  Skip undo", "EndIf",
        'Echo "Checking the files..."',
        f"WHDLAUNCH:crc -c WHDLAUNCH:files.crc >RAM:{CHECK_LOG}",
        "If WARN", f"  Copy RAM:{CHECK_LOG} WHDLAUNCH:{CHECK_LOG} QUIET",
        "  " + done("FAILED some files differ after unpacking"), "  Skip undo", "EndIf",
        f"Delete >NIL: {AMIGA_PACK} QUIET",
        done("OK"),
        f"Echo {q('Done: ' + title + ' is installed in ' + target + '.')}",
    ]
    x = pack["launch"][0]
    if start:
        lines += ['Echo "Starting it..."', "Wait 3", f"cd {q(target)}",
                  f"WHDLoad SLAVE={q(x['slave'])}" + "".join(" " + a for a in x["args"])]
    lines += ["Skip end",
              "Lab undo", f"Delete >NIL: {q(target)} {q(target + '.info')} ALL QUIET",
              "Lab cleanup", f"Delete >NIL: {AMIGA_PACK} QUIET",
              "Lab fail", 'Echo "*** The install did not work (see above). Nothing was added. ***"', "Wait 30",
              "Lab end"]
    return ("\n".join(lines) + "\n").encode("latin-1", "replace")


def disk(pack, letter, title, start=True):
    """The install floppy's bytes (OFS, volume WHDLAUNCH; tools/ofs.py)."""
    files = [("launch", script(pack, letter, title, start)),
             (whdupdate.REPORTS_FILE, b"This floppy records the install's result in the file 'done' (tools/whdpack.py).\n"),
             ("crc", open(CRC_TOOL, "rb").read()),
             ("lha", lha_tool()),
             ("files.crc", crc_list(pack, letter))]
    return ofs.make(whdlaunch.VOLUME, files)


def result(adf):
    """The install's result from the floppy: (None, "") while not done, (True, "") or (False, why + check.log)."""
    text = ofs.read_file(adf, DONE_FILE)
    if text is None:
        return None, ""
    text = text.decode("latin-1").strip()
    if text.startswith("OK"):
        return True, ""
    log = ofs.read_file(adf, CHECK_LOG)
    return False, text.replace("FAILED ", "", 1) + ("\n" + log.decode("latin-1") if log else "")


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--find":
        for path, size in grandis_find(sys.argv[2]):
            print(f"{size:>10}  {path}")
    elif len(sys.argv) == 2:
        data = open(sys.argv[1], "rb").read()
        p = read(data, sys.argv[1])
        print(f"{p['name']}: drawer {p['drawer']}, {len(p['files'])} files, {p['data_size'] // 1024} KB unpacked, "
              f"pack {p['size'] // 1024} KB, crc {p['crc']:08x}, aga {p['aga']}")
        import json
        print(json.dumps(whd_block(p, letter_of(p["drawer"])), indent=1))
    else:
        sys.exit(__doc__)
