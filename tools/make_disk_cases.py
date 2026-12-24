"""What the web launcher's code says about disks of the collection, for the Android app's test (AcornDiskTest):  python tools/make_disk_cases.py
Writes git-ignored launcher/data/acorn/disk_cases.json (it holds texts from the disks: never commit it)."""
import glob
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from launcher import paths                                      # noqa: E402
from launcher.acorn import adddisk, instructions, mmb, records   # noqa: E402

image = next(p for p in (paths.OUR_COLLECTION, paths._COLLECTION) if os.path.exists(p))
special = records.SOFT_BREAK_DISKS | {n for n, _ in records.SKIP_LINE_0}         # never a disk that is added
pairs = {}
for path in glob.glob(os.path.join(paths.ACORN_DATA, "card", "Launcher", "acorn", "disks", "*.txt")):
    for line in open(path, encoding="utf-8"):
        r = json.loads(line.split("\t", 2)[2])
        pairs[r["entry"]] = {k: r[k] for k in ("first", "second") if k in r}
c, out = adddisk.Local(image), []
for n, name in mmb.disks(image)[::3]:
    if n in special:
        continue
    side = c.read(adddisk.disk_at(n), mmb.DISK)
    d = {**mmb.contents(n, name, side), **pairs.get(n, {})}
    byname = {f["name"]: f for f in reversed(d["files"])}
    text = instructions.find(lambda _, x: side[byname[x]["at"]:byname[x]["at"] + byname[x]["size"]], [d], {"title": d["name"], "program": None, "disk": n}, [])
    out.append({"n": n, "name": d["name"], **pairs.get(n, {}), "fields": records.disk_fields(d), "text": text})
with open(os.path.join(paths.ACORN_DATA, "disk_cases.json"), "w", encoding="utf-8") as f:
    json.dump({"image": os.path.abspath(image), "offset": c.offset, "disks": out}, f, ensure_ascii=False)
print(len(out), "disks,", sum(bool(x["text"]) for x in out), "with instructions")
