"""The WHDLoad details of the demos on demos.hdf, for systems whose title list lacks them (Amiga-1): made from
prepare_whd_demos.py's records into the Android app and the web launcher (the same file twice). Names, folders and start
options only. No update floppies: those are on a card or not. Run again after new matches: python tools/make_demo_whd.py"""
import glob
import json
import os

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT = ("launcher/amiga/demo_whd.json", "android/app/src/main/assets/amiga/demo_whd.json")


def main():
    data = os.path.join(ROOT, "launcher", "data", "amiga")
    recs = json.load(open(os.path.join(data, "demo-records.json"), encoding="utf-8"))
    keys = {}
    for f in glob.glob(os.path.join(ROOT, "backups", "multicore1-card-list-2026-12-29", "library", "demos", "*.txt")):
        for line in open(f, encoding="utf-8"):
            entry, _, rec = line.rstrip("\n").split("\t", 2)
            keys[entry] = json.loads(rec)["key"]
    out = {keys[e]: {k: v for k, v in w.items() if k not in ("update", "slaves", "site")} for e, w in recs.items()}
    assert len(out) == len(recs)
    text = "{\n" + ",\n".join(f"{json.dumps(k, ensure_ascii=False)}: {json.dumps(out[k], ensure_ascii=False)}" for k in sorted(out)) + "\n}\n"
    for p in OUT:
        with open(os.path.join(ROOT, p), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    print(len(out), "demos,", len(text), "bytes")


if __name__ == "__main__":
    main()
