"""The WHDLoad blocks for the list's demos and the update floppies for those with a newer slave (step 2 of docs/screen.md,
"WHDLoad demos"). Makes files only, nothing on a card: launcher/data/amiga/demo-records.json {entry: whd block},
demo-remove.json and card/Launcher/whdupdate/demos-<entry>.adf. Needs tools/match_whd_demos.py's result and
whdload.de's weekly demo pack, unpacked once (hst-imager), in launcher/data/amiga/whd-installs-<date>/.

    ../amiga-tango/toolchain/amitools-venv/Scripts/python tools/prepare_whd_demos.py
"""
import glob, json, os, shutil, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(os.path.dirname(ROOT), "amiga-tango", "tools"), os.path.join(ROOT, "tools")]
import lhafile  # noqa: E402
import whdslave  # noqa: E402
import whdupdate  # noqa: E402
import match_whd_demos  # noqa: E402

OUT = match_whd_demos.OUT


def main():
    packs = sorted(glob.glob(os.path.join(OUT, "whd-installs-*")))[-1]
    demos = [p for p in json.load(open(os.path.join(OUT, "whd-demos.json"), encoding="utf-8")) if p["entry"]]
    installs, by_sha, by_name = {}, {}, {}
    for f in glob.glob(os.path.join(packs, "*.lha")):
        site = os.path.basename(f)[:-4]
        a = lhafile.LhaFile(f)
        files = {n.replace("\\", "/"): a.read(n) for n in a.namelist() if n.lower().endswith(".slave") or n.lower().endswith("readme")}
        installs[site] = files
        for n, data in files.items():
            if n.lower().endswith(".slave"):
                by_sha.setdefault(whdslave.info(data)["sha256"], set()).add(site)
                by_name.setdefault(n.split("/")[-1].lower(), set()).add(site)
    card = os.path.join(OUT, "card", "Launcher", "whdupdate")
    shutil.rmtree(card, ignore_errors=True)         # our own output, made anew
    os.makedirs(card)
    records, report = {}, []
    with tempfile.TemporaryDirectory() as tmp:
        for site, files in installs.items():
            for n, data in files.items():
                p = os.path.join(tmp, site, *[x for x in n.split("/") if x not in ("", "..")][-2:])
                os.makedirs(os.path.dirname(p), exist_ok=True)
                open(p, "wb").write(data)
        whdupdate._packages = lambda: {n.lower(): os.path.join(tmp, n) for n in installs}
        for p in demos:
            w = p["whd"]
            if not w["site"] or w["site"] not in installs:
                hit = set.union(set(), *(by_sha.get(s["sha256"], set()) for s in p["slaves"].values()))
                hit = hit or set.union(set(), *(by_name.get(n.lower(), set()) for n in p["slaves"]))
                w["site"] = hit.pop() if len(hit) == 1 else None
                report.append(f"{p['entry']} {p['file']}: whdload.de's {w['site']} (by its slave)")
            ups = whdupdate.find({**p, "title": w["site"]}) if w["site"] else []
            for u in ups:
                report.append(f"{p['entry']} {p['title']}: {u['slave']} {u['from']} -> {u['to']}" + ("" if u["ok"] else f"  NOT OFFERED: {u['why']}"))
            ups = [u for u in ups if u["ok"]]
            if ups:
                x = p["launch"][0]
                path = whdupdate.disk_path("demos", p["entry"])
                open(os.path.join(card, os.path.basename(path)), "wb").write(whdupdate.disk(p["dir"], ups, (x["slave"], x["args"])))
                w["update"] = {"adf": path, "slaves": [{k: u[k] for k in ("slave", "from", "to")} for u in ups]}
            if not w["site"]:
                del w["site"]
            records[p["entry"]] = w
    json.dump(records, open(os.path.join(OUT, "demo-records.json"), "w", encoding="utf-8"), indent=1, ensure_ascii=False)
    json.dump(match_whd_demos.REMOVE, open(os.path.join(OUT, "demo-remove.json"), "w"))
    print("\n".join(report))
    print(f"{len(records)} titles, {len(os.listdir(card))} update floppies, {len(match_whd_demos.REMOVE)} titles to remove, both lists: "
          f"{sorted(set(records) & set(match_whd_demos.REMOVE))}")


if __name__ == "__main__":
    main()
