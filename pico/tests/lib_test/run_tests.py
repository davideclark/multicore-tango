"""Host test of the Pico firmware's master title list (pico/FPGA-Companion/src/lib.c; from amiga-tango/tools/lib_test).

  python pico/tests/lib_test/run_tests.py

Copies lib.c and favs.c next to host stubs (stubs/: FreeRTOS, FatFS on stdio in a scratch folder), compiles them with
harness.c and runs command scripts through them, comparing the output line by line (tabs shown as "|"). Needs gcc
(on PATH, or the WinLibs package).
"""
import glob, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "..", "FPGA-Companion", "src")
BUILD = tempfile.mkdtemp()
for f in ("lib.c", "lib.h", "favs.c", "favs.h"):
    shutil.copy(os.path.join(SRC, f), BUILD)          # away from the real sdc.h, which the stubs replace
gcc = shutil.which("gcc") or (glob.glob(os.path.expanduser(
    "~/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs*/mingw64/bin/gcc.exe")) or [None])[0]
if not gcc:
    sys.exit("no gcc found")
EXE = os.path.join(BUILD, "harness.exe")
subprocess.run([gcc, "-Wall", "-Wextra", "-Werror", "-O1", "-I" + os.path.join(HERE, "stubs"), "-I" + BUILD, "-o", EXE,
                os.path.join(HERE, "harness.c"), os.path.join(BUILD, "lib.c"), os.path.join(BUILD, "favs.c")],
               check=True)

L = "card/Launcher/library"
PD1 = '{"entry":1583,"title":"Pinball Dreams","folder":"P","disks":[{"label":"1","path":"Games/P/Pinball Dreams_Disk1.adf"},{"label":"2","path":"Games\\/P\\/Pinball Dreams_Disk2.adf"}]}'
POW = '{"entry":1525,"title":"P.O.W","folder":"P","disks":[{"label":"1","path":"Games/P/P.O.W..adf"}]}'
WB = '{"entry":3,"title":"Workbench 3.1","folder":"","disks":[{"label":"1","path":"Workbench/wb31.adf"},{"label":"2","path":"top.adf"}]}'
SETUP = f"""
mkdir card
mkdir card/Launcher
mkdir {L}
mkdir {L}/games
mkdir {L}/workbench
mkdir {L}/incoming
write {L}/version.txt 1\\ngames/P 1\\nworkbench/_ 1\\n
write {L}/changes.log 1 init\\n
write {L}/next.txt games 2520\\ndemos 2300\\nutils 3\\nworkbench 10\\n
write {L}/games/P.txt 1583\\t1\\t{PD1}\\n1525\\t1\\t{POW}\\n
write {L}/workbench/_.txt 3\\t1\\t{WB}\\n
"""

fails = 0


def case(name, script, expect, setup=True):
    """Run one script in a fresh card folder; expect is the output lines that are not the echoed commands."""
    global fails
    d = tempfile.mkdtemp()
    r = subprocess.run([EXE], input=(SETUP if setup else "") + script, capture_output=True, text=True, cwd=d,
                       encoding="utf-8")
    got = [l.strip() for l in r.stdout.splitlines() if not l.startswith("> ") and l.strip()]
    want = [l.strip() for l in expect.strip().splitlines() if l.strip()]
    if got != want or "DEADLOCK" in r.stdout:
        fails += 1
        print(f"FAIL {name}\n--- got:\n" + "\n".join(got) + "\n--- expected:\n" + "\n".join(want))
    else:
        print(f"ok   {name}")
    shutil.rmtree(d, ignore_errors=True)


case("version", "lib version", "games/P 1\nworkbench/_ 1\nOK 1")

case("no list on the card", "lib version\ndisk card/Games/P/x.adf",
     "ERROR: no title list on the card (card/Launcher/library)\nNONE -1", setup=False)

case("get", "lib get games/1525 P\nlib get games/1525 Q\nlib get games/9 P",
     f"1525|1|{POW}\nOK\nERROR: not found\nERROR: not found")

case("newentry: numbers handed out once", f"lib newentry games\nlib newentry games\nlib newentry demos\nlib newentry fish\ncat {L}/next.txt",
     "OK 2520\nOK 2521\nOK 2300\nusage: lib newentry games|demos|utils|workbench\n"
     "games 2522\ndemos 2301\nutils 3\nworkbench 10")

XOR = '{"entry":2520,"title":"Xor","folder":"X","disks":[{"label":"1","path":"Games/X/Xor.adf"}]}'
case("put a new title", f"""
write {L}/incoming/a.json {XOR}\\n
lib put games/2520 - 0 a.json
lib version
cat {L}/games/X.txt
exists {L}/incoming/a.json
lib changes 1
lib changes 2
cat {L}/changes.log
disk card/Games/X/Xor.adf
""", f"""OK 2
games/P 1
workbench/_ 1
games/X 2
OK 2
2520|2|{XOR}
NO
games/X
OK 2
OK 2
1 init
2 put games/X 2520
TITLE games/2520""")

PD1b = PD1.replace("Pinball Dreams\"", "Pinball Dreams (edited)\"")
case("edit at the right rev, then a stale one is refused", f"""
write {L}/incoming/b.json {PD1b}
lib put games/1583 P 1 b.json
write {L}/incoming/b.json {PD1b}
lib put games/1583 P 1 b.json
lib get games/1583 P
cat {L}/games/P.txt
""", f"""OK 2
ERROR: CHANGED 2
1583|2|{PD1b}
OK
1583|2|{PD1b}
1525|1|{POW}""")

POWq = POW.replace('"folder":"P"', '"folder":"Q"')
case("a title moving letter", f"""
write {L}/incoming/c.json {POWq}
lib put games/1525 P 1 c.json
cat {L}/games/P.txt
cat {L}/games/Q.txt
lib version
lib changes 1
""", f"""OK 2
1583|1|{PD1}
1525|2|{POWq}
games/P 2
workbench/_ 1
games/Q 2
OK 2
games/Q
games/P
OK 2""")

case("a new title with a number in use (the refused upload is deleted too)", f"""
write {L}/incoming/d.json {POW}
lib put games/1525 - 0 d.json
exists {L}/incoming/d.json
""", "ERROR: EXISTS 1\nNO")

case("an edit of a title removed elsewhere", f"""
write {L}/incoming/d.json {POW}
lib put games/1525 Q 1 d.json
""", "ERROR: CHANGED 0")

case("bad records", f"""
write {L}/incoming/e.json not json
lib put games/1525 P 1 e.json
write {L}/incoming/e.json {{"entry":1525,"title":"P.O.W"}}
lib put games/1525 P 1 e.json
write {L}/incoming/e.json {POW.replace("1525", "1526")}
lib put games/1525 P 1 e.json
write {L}/incoming/e.json {{"entry":1525,\\n"title":"P.O.W","folder":"P"}}
lib put games/1525 P 1 e.json
lib put games/1525 P 1 nothere.json
lib put games/1525 P 1 ../version.txt
lib put fish/1 P 1 e.json
cat {L}/games/P.txt
""", f"""ERROR: the record must be one line of compact JSON with a title
ERROR: the record needs a "folder" (0, A..Z, or empty)
ERROR: the record's "entry" is not that number
ERROR: the record must be one line of compact JSON with a title
ERROR: cannot read incoming/nothere.json (4)
usage: lib put <section>/<number> <letter>|- <rev> <file in incoming/>
usage: lib put <section>/<number> <letter>|- <rev> <file in incoming/>
1583|1|{PD1}
1525|1|{POW}""")

case("remove: the title, its pictures, pad mapping and favourite", f"""
mkdir {L}/media
mkdir {L}/media/games
mkdir {L}/media/games/15
mkdir {L}/media/games/15/1583
mkdir {L}/media/games/15/1583/manual
write {L}/media/games/15/1583/cover.jpg x
write {L}/media/games/15/1583/manual/001.jpg x
mkdir card/Launcher/padmaps
write card/Launcher/padmaps/games-1583.txt 1 r2 key 4f
fav add games/1583
fav add games/1525
lib remove games/1583 P 2
lib remove games/1583 P 1
cat {L}/games/P.txt
exists {L}/media/games/15/1583
exists {L}/media/games/15
exists card/Launcher/padmaps/games-1583.txt
fav
lib remove games/1583 P 2
cat {L}/changes.log
""", f"""OK
OK
ERROR: CHANGED 1
OK 2
1525|1|{POW}
NO
YES
NO
fav games/1525
OK 1
ERROR: CHANGED 0
1 init
2 remove games/P 1583""")

case("disk to title (pad mapping)", """
disk card/Games/P/Pinball Dreams_Disk1.adf
disk card/Games/P/Pinball Dreams_Disk2.adf
disk card/games/p/pinball dreams_disk1.ADF
disk card/Games/P/P.O.W..adf
disk card/Workbench/wb31.adf
disk card/top.adf
disk card/other.adf
disk card/Saved/mine.adf
disk card/Games/P/Unknown.adf
disk card/Games/Q/P.O.W..adf
""", """TITLE games/1583
TITLE games/1583
TITLE games/1583
TITLE games/1525
TITLE workbench/3
TITLE workbench/3
NONE 0
NONE 0
NONE 0
NONE 0""")

case("a failed write changes nothing", f"""
write {L}/incoming/b.json {PD1b}
failwrite 1
lib put games/1583 P 1 b.json
failwrite 0
cat {L}/games/P.txt
exists {L}/games/P.txt.new
lib version
""", f"""ERROR: cannot write card/Launcher/library/games/P.txt (1)
1583|1|{PD1}
1525|1|{POW}
NO
games/P 1
workbench/_ 1
OK 1""")

case("power-on recovery", f"""
write {L}/games/P.txt.new half written
write {L}/games/Q.txt.new 7\\t5\\t{{"entry":7,"title":"Q","folder":"Q"}}\\n
write {L}/changes.log 1 init\\n5 put games/Q 7\\n
boot
cat {L}/games/P.txt
exists {L}/games/P.txt.new
cat {L}/games/Q.txt
lib version
""", f"""lib: dropped a half-written change to card/Launcher/library/games/P.txt
lib: finished replacing card/Launcher/library/games/Q.txt
lib: version 1 -> 5 from the log
1583|1|{PD1}
1525|1|{POW}
NO
7|5|{{"entry":7,"title":"Q","folder":"Q"}}
games/P 1
workbench/_ 1
games/Q 5
OK 5""")

LONG = '{"entry":1600,"title":"Long","folder":"P","description":"' + "x" * 9000 + '","disks":[{"label":"1","path":"Games/P/Long.adf"}]}'
many = "".join(f"{2000 + i}\\t1\\t{{\"entry\":{2000 + i},\"title\":\"T{i}\",\"folder\":\"P\",\"disks\":[{{\"label\":\"1\",\"path\":\"Games/P/T{i}.adf\"}}]}}\\n" for i in range(400))
case("long lines and files across many pieces", f"""
write {L}/games/P.txt {many}
write {L}/incoming/l.json {LONG}
lib put games/1600 - 0 l.json
disk card/Games/P/T399.adf
disk card/Games/P/Long.adf
lib remove games/2000 P 1
disk card/Games/P/T0.adf
disk card/Games/P/T1.adf
disk card/Games/P/Long.adf
""", """OK 2
TITLE games/2399
TITLE games/1600
OK 3
NONE 0
TITLE games/2001
TITLE games/1600""")

# lib read: the pieces put back together are the file, each piece's CRC right
import base64, binascii, re
d = tempfile.mkdtemp()
script = SETUP + "".join(f"lib read games/P.txt {o} 100\n" for o in range(0, 600, 100))
script += "lib read games/P.txt 0 5000\nlib read nothere.txt 0 10\nlib read ../x 0 10\n"
r = subprocess.run([EXE], input=script, capture_output=True, text=True, cwd=d, encoding="utf-8")
want = open(os.path.join(d, *L.split("/"), "games", "P.txt"), "rb").read()
got, ok = b"", True
for m in re.finditer(r"^DATA (\d+) (\d+) ([0-9a-f]{8}) (\S+)$", r.stdout, re.M):
    data = base64.b64decode(m.group(4))
    ok &= len(data) == int(m.group(2)) and binascii.crc32(data) == int(m.group(3), 16)
    if len(got) == int(m.group(1)):
        got += data
whole = re.findall(r"^DATA 0 (\d+) ", r.stdout, re.M)
if ok and got == want and whole[-1] == str(len(want)) and f"OK {len(want)}" in r.stdout \
        and "ERROR: no such file" in r.stdout and "usage: lib read" in r.stdout:
    print("ok   lib read: the pieces, with their CRCs, make the file")
else:
    fails += 1
    print("FAIL lib read", ok, got == want, whole, r.stdout[-400:])
shutil.rmtree(d, ignore_errors=True)

rec = XOR.encode()
pieces = [rec[i:i + 40] for i in range(0, len(rec), 40)]
w, off = "", 0
for p in pieces:
    w += f"lib write w.json {off} {base64.b64encode(p).decode()}\n"
    off += len(p)
case("lib write: a record in pieces, then put", w + f"""
lib write w.json 3 QUJD
lib write ../x 0 QUJD
lib write w.json 0 !!!
lib put games/2520 - 0 w.json
cat {L}/games/X.txt
""", "\n".join(f"OK {min(40 * (i + 1), len(rec))}" for i in range(len(pieces))) + f"""
ERROR: incoming/w.json is {len(rec)} bytes, not 3
usage: lib write <file in incoming/> <offset> <base64>
ERROR: not base64 (at most 200 bytes a piece)
OK 2
2520|2|{XOR}""")

SYS1 = '{"format":1,"machines":{"A500+":{"T":0,"K":2}}}'
SYS2 = '{"format":1,"machines":{"A500+":{"T":0,"K":1}}}'
case("lib system: versioned like a title, stale rev refused, power cut recovered", f"""
write {L}/system.json {{"format":1}}\\n
write {L}/incoming/s.json {SYS1}\\n
lib system s.json 0
cat {L}/system.json
exists {L}/incoming/s.json
lib version
lib changes 1
write {L}/incoming/s.json {SYS2}
lib system s.json 0
write {L}/incoming/s.json {SYS2}
lib system s.json 2
cat {L}/system.json
write {L}/incoming/s.json [1]
lib system s.json 3
lib system s.json
write {L}/system.json.new {{"format":9}}
boot
cat {L}/system.json
exists {L}/system.json.new
""", f"""OK 2
{SYS1}
NO
games/P 1
workbench/_ 1
system 2
OK 2
system
OK 2
ERROR: CHANGED 2
OK 3
{SYS2}
ERROR: system.json must be a JSON object with a "format"
usage: lib system <file in incoming/> <rev>
lib: dropped a half-written change to card/Launcher/library/system.json
{SYS2}
NO""")

# ---- the Acorns' list ("lib acorn ..."), with the Amiga's beside it: neither may touch the other ----
A = "card/Launcher/acorn"
ZAL = '{"title":"Zalaga","entry":1209,"section":"beeb","folder":"Z","disk":27,"start":{"type":["PA.=&1900:CH.\\"ZALAGA\\""]}}'
D360 = '{"title":"Disk 360","entry":360,"section":"disks","folder":"3","more":true}'
JSON = lambda t: t.replace("\\", "\\\\")
ASETUP = f"""
mkdir {A}
mkdir {A}/beeb
mkdir {A}/disks
mkdir {A}/incoming
write {A}/version.txt 7\\nbeeb/Z 3\\ndisks/3 7\\n
write {A}/changes.log 7 init\\n
write {A}/next.txt beeb 1217\\nelectron 604\\natom 1106\\ndisks 1021\\n
write {A}/beeb/Z.txt 1209\\t3\\t{ZAL}\\n
write {A}/disks/3.txt 360\\t7\\t{D360}\\n
"""
AMIGA_SAME = f"""
lib version
cat {L}/changes.log
cat {L}/next.txt
fav
"""
SAME = """games/P 1
workbench/_ 1
OK 1
1 init
games 2520
demos 2300
utils 3
workbench 10
OK 0"""

case("acorn: version, get, newentry", ASETUP + f"lib acorn version\nlib acorn get beeb/1209 Z\nlib acorn get disks/360 3\nlib acorn newentry beeb\n"
     f"lib acorn newentry games\nlib acorn get games/1583 P\nlib get beeb/1209 Z\ncat {A}/next.txt" + AMIGA_SAME,
     f"beeb/Z 3\ndisks/3 7\nOK 7\n1209|3|{ZAL}\nOK\n360|7|{D360}\nOK\nOK 1217\nusage: lib acorn newentry beeb|electron|atom|disks\n"
     f"usage: lib get <section>/<number> <letter>\nusage: lib get <section>/<number> <letter>\nbeeb 1218\nelectron 604\natom 1106\ndisks 1021\n" + SAME)

case("acorn: no list on the card", "lib acorn version\nfav acorn\nboot acorn", "ERROR: no title list on the card (card/Launcher/acorn)\nOK 0")

ZALt = ZAL.replace('"disk":27', '"disk":27,"tested":"2026-12-24"')
case("acorn: edit, stale edit, new title, changes", ASETUP + f"""
write {A}/incoming/a.json {ZALt}
lib acorn put beeb/1209 Z 3 a.json
write {A}/incoming/a.json {ZALt}
lib acorn put beeb/1209 Z 3 a.json
write {A}/incoming/a.json {ZAL.replace("1209", "1217")}
lib acorn put beeb/1217 - 0 a.json
lib acorn changes 7
lib acorn version
cat {A}/beeb/Z.txt
cat {A}/changes.log
exists {A}/incoming/a.json
""" + AMIGA_SAME, f"""OK 8
ERROR: CHANGED 8
OK 9
beeb/Z
OK 9
beeb/Z 9
disks/3 7
OK 9
1209|8|{ZALt}
1217|9|{ZAL.replace("1209", "1217")}
7 init
8 put beeb/Z 1209
9 put beeb/Z 1217
NO
""" + SAME)

case("acorn: favourites of their own; remove takes the pictures and the favourite, not the Amiga's", ASETUP + f"""
mkdir {A}/media
mkdir {A}/media/beeb
mkdir {A}/media/beeb/12
mkdir {A}/media/beeb/12/1209
write {A}/media/beeb/12/1209/shot.webp x
mkdir card/Launcher/padmaps
write card/Launcher/padmaps/beeb-1209.txt x
fav acorn add beeb/1209
fav acorn add atom/890
fav acorn add atom/890
fav add games/1583
fav acorn
fav
lib acorn remove beeb/1209 Z 3
exists {A}/media/beeb/12/1209
exists card/Launcher/padmaps/beeb-1209.txt
fav acorn
fav acorn remove atom/890
fav acorn fish
fav
cat {A}/favorites.txt
exists {A}/favorites.txt.new
""", "OK\nOK\nOK\nOK\nfav beeb/1209\nfav atom/890\nOK 2\nfav games/1583\nOK 1\nOK 8\nNO\nYES\nfav atom/890\nOK 1\nOK\n"
     "usage: fav [add|remove <section>/<number>]\nfav games/1583\nOK 1\nNO")

case("acorn: system, read and write", ASETUP + f"""
lib acorn write s.json 0 {base64.b64encode(b'{"format":1}').decode()}
lib acorn system s.json 0
cat {A}/system.json
exists {L}/system.json
exists {L}/incoming/s.json
lib acorn read system.json 0 5
""" + AMIGA_SAME, f"""OK 12
OK 8
{{"format":1}}
NO
NO
DATA 0 5 {binascii.crc32(b'{"for'):08x} {base64.b64encode(b'{"for').decode()}
OK 13
""" + SAME)

case("acorn: power-on recovery, each list for itself", ASETUP + f"""
write {A}/beeb/Z.txt.new half
write {A}/beeb/Q.txt.new 5\\t9\\t{{"entry":5,"title":"Q","folder":"Q"}}\\n
write {A}/changes.log 7 init\\n9 put beeb/Q 5\\n
write {L}/games/P.txt.new half
boot acorn
exists {A}/beeb/Z.txt.new
exists {L}/games/P.txt.new
lib acorn version
boot
exists {L}/games/P.txt.new
""", """lib: finished replacing card/Launcher/acorn/beeb/Q.txt
lib: dropped a half-written change to card/Launcher/acorn/beeb/Z.txt
lib: version 7 -> 9 from the log
NO
YES
beeb/Z 3
disks/3 7
beeb/Q 9
OK 9
lib: dropped a half-written change to card/Launcher/library/games/P.txt
NO""")

print("all passed" if not fails else f"{fails} failed")
sys.exit(1 if fails else 0)
