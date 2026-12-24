"""The Pico's list code (lib.c, favs.c) with the real first Acorn list:  python pico/tests/lib_test/real_list.py

Needs launcher/data/acorn/card (python -m launcher.acorn.make_list); works on a copy of its text files. Reads every title, changes the
largest record of the largest file, adds and removes a title, stars one, and compares everything else with the original."""
import glob
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "..", "FPGA-Companion", "src")
LIST = os.path.join(HERE, "..", "..", "..", "launcher", "data", "acorn", "card", "Launcher", "acorn")
work = tempfile.mkdtemp()
for f in ("lib.c", "lib.h", "favs.c", "favs.h"):
    shutil.copy(os.path.join(SRC, f), work)
gcc = shutil.which("gcc") or glob.glob(os.path.expanduser("~/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs*/mingw64/bin/gcc.exe"))[0]
exe = os.path.join(work, "harness.exe")
subprocess.run([gcc, "-O1", "-I" + os.path.join(HERE, "stubs"), "-I" + work, "-o", exe, os.path.join(HERE, "harness.c"),
                os.path.join(work, "lib.c"), os.path.join(work, "favs.c")], check=True)
card = os.path.join(work, "card", "Launcher", "acorn")
os.makedirs(os.path.join(card, "incoming"))
letters = {}
for p in glob.glob(os.path.join(LIST, "**", "*.txt"), recursive=True) + [os.path.join(LIST, x) for x in ("system.json", "changes.log")]:
    rel = os.path.relpath(p, LIST).replace("\\", "/")
    os.makedirs(os.path.dirname(os.path.join(card, rel)), exist_ok=True)
    shutil.copy(p, os.path.join(card, rel))
    if "/" in rel:
        with open(p, encoding="utf-8", newline="\n") as f:
            letters[rel[:-4]] = f.read().splitlines()


def run(commands):
    r = subprocess.run([exe], input="\n".join(commands) + "\n", capture_output=True, text=True, encoding="utf-8", cwd=work, timeout=100)
    assert r.returncode == 0 and "DEADLOCK" not in r.stdout, r.stdout[-300:]
    out, cur = [], None
    for line in r.stdout.splitlines():
        if line.startswith("> "):
            cur = []
            out.append(cur)
        elif cur is not None and line.strip():
            cur.append(line)
    assert len(out) == len(commands), (len(out), len(commands))
    return out


def upload(name, rec):
    with open(os.path.join(card, "incoming", name), "w", encoding="utf-8", newline="\n") as f:
        f.write(json.dumps(rec, ensure_ascii=False, separators=(",", ":")))


t0 = time.time()
gets = [(k, line) for k, lines in letters.items() for line in lines]
out = run(["boot acorn", "lib acorn version"] + [f"lib acorn get {k.split('/')[0]}/{x.split(chr(9))[0]} {k[-1]}" for k, x in gets])
assert out[1][-1] == "OK 1" and len(out[1]) == len(letters) + 2, out[1][-3:]
wrong = [k for (k, line), o in zip(gets, out[2:]) if o != [line.replace("\t", "|"), "OK"]]
assert not wrong, wrong[:5]
print(f"every title read by the Pico's code: {len(gets)} in {len(letters)} files ({time.time() - t0:.0f} s)")

big = max(letters, key=lambda k: sum(map(len, letters[k])))
line = max(letters[big], key=len)
sec, entry = big.split("/")[0], line.split("\t")[0]
rec = json.loads(line.split("\t", 2)[2])
rec["notes"] = "x" * 2000
upload("a.json", rec)
new = {"title": "Zz Test", "entry": 0, "section": "beeb", "folder": "Z", "profile": "beeb"}
top = max(int(x.split("\t")[0]) for k, v in letters.items() if k.startswith("beeb/") for x in v) + 1
upload("b.json", {**new, "entry": top})
upload("c.json", rec)
gone = letters["electron/A"][0].split("\t")[0]
out = run(["boot acorn", f"lib acorn put {sec}/{entry} {big[-1]} 1 a.json", "lib acorn newentry beeb", f"lib acorn put beeb/{top} - 0 b.json",
           f"lib acorn put {sec}/{entry} {big[-1]} 1 c.json", f"lib acorn remove electron/{gone} A 1", f"fav acorn add beeb/{top}", "lib acorn version"])
want = [["OK 2"], [f"OK {top}"], ["OK 3"], ["ERROR: CHANGED 2"], ["OK 4"]]
assert out[1:6] == want, out[1:6]
assert out[6][-1].startswith("OK") and out[7][-1] == "OK 4", out[6:]
now = {}
for k in letters:
    with open(os.path.join(card, *k.split("/")) + ".txt", encoding="utf-8", newline="\n") as f:
        now[k] = f.read().splitlines()
for k, lines in letters.items():
    expect = [f"{entry}\t2\t" + json.dumps(rec, ensure_ascii=False, separators=(",", ":")) if k == big and x == line else x
              for x in lines if not (k == "electron/A" and x.split("\t")[0] == gone)]
    if k == "beeb/Z":
        expect.append(f"{top}\t3\t" + json.dumps({**new, "entry": top}, separators=(",", ":")))
    assert now[k] == expect, k
print(f"changed {sec}/{entry} in the largest file ({big}, {sum(len(x.encode()) for x in letters[big])} bytes), added, removed, starred: all others untouched")
shutil.rmtree(work, ignore_errors=True)
print("PASS")
