"""The WHDLoad demos on demos.hdf, matched to the title list's demos and to whdload.de's install packages (step 1 of
Play WHDLoad and slave updates for demos). Only reads; writes launcher/data/amiga/whd-demos.json (git-ignored) and
whd-demos-unclear.tsv beside it, for the user to look through.

    ../amiga-tango/toolchain/amitools-venv/Scripts/python tools/match_whd_demos.py <saved whdload.de/demos/all.html>
"""
import concurrent.futures, difflib, glob, html, io, json, os, re, sys, unicodedata, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
AMIGA = os.path.join(os.path.dirname(ROOT), "amiga-tango")
sys.path.insert(0, os.path.join(AMIGA, "tools"))
import lhafile  # noqa: E402
import amiga_icon  # noqa: E402
import whdslave  # noqa: E402

NAS = "//DS1621plus/Software/DriveD/Amiga/WHDLoad Collection/Demos"
LIST = os.path.join(AMIGA, "web", "cache", "multicore-1", "demos")
OUT = os.path.join(ROOT, "launcher", "data", "amiga")
WORDS = {"zero": "0", "one": "1", "two": "2", "three": "3", "four": "4", "five": "5", "ii": "2", "iii": "3", "iv": "4"}

# Settled by eye (2026-12-29): the same demo under another spelling of its name or group
HAND = {"AntediluvianSloppySpectacle": 44, "BreathOfTheMuse": 311, "DerrynHinchDemo": 519, "Ecliptica": 602, "FasterThanHell": 691,
        "HoneyComb": 924, "HuntFor7thOctober": 941, "Innership": 1004, "KrestMassLeftovers": 1109, "Love&Anarchy": 1169,
        "MiseryDentro2": 1332, "Nugget": 1450, "Odyssey": 1460, "QED": 1643, "Semi93Invitation": 1779, "Software": 1837,
        "SteveVizard": 1900, "StopFacism": 1903, "VectorBallsDemo": 2097, "VirtualWorld": 2130, "WeWillSmashYou": 2162,
        "WickedSensation": 2181, "WithVectorsToHeaven": 2192, "Excess": 2224}

# The user's answers (Google Sheet "WHDLoad demos to match", 2026-12-29): package -> entry, None = no title for it
ANSWERS = {"3DDemo2": 20, "BIGDemo": 240, "RinkADink": 1724, "Roots2": 1733, "WorldOfCommodore_v1.4_Sanity": 2200, "Ilyad": 970, "VectorBallsDemo": 2098}
# Older versions of a demo that is in the list: to leave the list (their disk files stay on the card)
REMOVE = [19, 62, 349, 555, 654, 669, 969, 1067, 1139, 1356, 1636, 1763, 2097, 2201]
# whdload.de writes these groups short
SHORT = {"tristarredsectorinc": "trsi", "tristar": "trsi", "silents": "tsl", "cryptoburners": "crb"}


def words(s):
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode().replace("'", "").replace("&", " and ")
    s = re.sub(r"(?<=[a-z])(?=[A-Z0-9])|(?<=[0-9])(?=[A-Za-z])|(?<=[A-Z])(?=[A-Z][a-z])", " ", s)
    return [WORDS.get(w, w) for w in re.findall(r"[a-z0-9]+", s.lower())]


def norm(s):
    s = re.sub(r"^(.*), The\b", r"The \1", s)
    w = words(s)
    return "".join(w[1:] if len(w) > 1 and w[0] == "the" else w)


def groups(s):
    return {g for g in (norm(x) for x in re.split(r"&|,|\+|/| and ", s or "")) if g}


def same_group(a, b):
    return any(x == y or (min(len(x), len(y)) >= 4 and (x in y or y in x)) for x in a for y in b)


def read(p):
    """The package as it lies on demos.hdf: drawer, icons with their slaves, and the slaves themselves."""
    problems, launches, sl = [], [], {}
    with zipfile.ZipFile(os.path.join(NAS, p["file"])) as z:
        inner = [n for n in z.namelist() if n.lower().endswith(".lha")]
        if not inner:
            return None, [f"{p['file']}: no .lha inside"]
        lha = lhafile.LhaFile(io.BytesIO(z.read(inner[0])))
    names = {n.replace("\\", "/"): n for n in lha.namelist()}
    slaves = {k.lower(): k for k in names if k.lower().endswith(".slave")}
    for k, raw in names.items():
        if not k.lower().endswith(".info") or k.count("/") != 1:
            continue
        try:
            icon = amiga_icon.read(lha.read(raw))
        except Exception as e:
            problems.append(f"{p['file']}: icon {k}: {e}")
            continue
        if not icon or not icon[0] or "whdload" not in icon[0].lower():
            continue
        slave = next((t.split("=", 1)[1].strip() for t in icon[1] if t.upper().startswith("SLAVE=")), None)
        folder = k.split("/")[0]
        if not slave or f"{folder}/{slave}".lower() not in slaves:
            problems.append(f"{p['file']}: icon {k} names slave {slave!r}, not in the package")
            continue
        launches.append({"icon": k.split("/")[1][:-5], "slave": slaves[f"{folder}/{slave}".lower()].split("/")[1],
                         "args": amiga_icon.whdload_args(icon[1])})
    if not launches:
        return None, problems + [f"{p['file']}: no WHDLoad icon"]
    for k in slaves.values():
        try:
            i = whdslave.info(lha.read(names[k]))
            sl[k.split("/")[1]] = {"sha256": i["sha256"], "release": whdslave.release(i), "current_dir": i["current_dir"]}
        except Exception as e:
            problems.append(f"{p['file']}: {k}: {e}")
    letter = p["title"][0].upper() if p["title"][0].isalpha() else "0"       # as build_hdd.py
    return {"title": p["title"], "file": p["file"], "aga": p["aga"], "dir": f"{letter}/{next(iter(slaves.values())).split('/')[0]}",
            "launch": launches, "slaves": sl}, problems


def block(p):
    """The record's "whd", as the games have it, plus "site" (whdload.de/demos/<site>.lha) and its own disk and memory."""
    cmd = lambda l: " ".join(["whd", f'"DH1:{p["dir"]}"', f'"{l["slave"]}"', *l["args"]])
    return {"title": p["title"], "site": p["site"], "dir": p["dir"], "aga": p["aga"], "hdd": ["HDD/system.hdf", "HDD/demos.hdf"], "options": {"Q": 3},
            "launch": [{"label": l["icon"], "slave": l["slave"], "args": l["args"], "command": cmd(l)} for l in p["launch"]],
            "slaves": {k: {"release": v["release"], "sha256": v["sha256"], "dir": v["current_dir"]} for k, v in p["slaves"].items()}}


def main():
    packs = json.load(open(os.path.join(AMIGA, "web", "whdload-demos.json"), encoding="utf-8"))
    with concurrent.futures.ThreadPoolExecutor(8) as ex:
        got = list(ex.map(read, packs))
    problems = [x for _, ps in got for x in ps]
    titles = [json.loads(l.rstrip("\n").split("\t", 2)[2]) for f in glob.glob(os.path.join(LIST, "*.txt")) for l in open(f, encoding="utf-8") if l.strip()]
    page = open(sys.argv[1], encoding="utf-8", errors="replace").read()
    site = [(n, html.unescape(re.sub("<[^>]*>", "", t)), d) for n, t, d in
            re.findall(r'<A HREF="([^"/]+)\.lha">(.*?)</A>.*?(\d{4}-\d\d-\d\d)', page, re.I)]

    def pick(p, group, rows):
        """rows: (name, groups, thing). (things, sure): the same name and group, else what comes near."""
        n = norm(p["title"])
        exact = [r for r in rows if norm(r[0]) == n]
        both = [r for r in exact if same_group(group, r[1])]
        if len(both) == 1:
            return both, True
        near = both or exact or sorted((r for r in rows if same_group(group, r[1]) and
                                        difflib.SequenceMatcher(None, norm(r[0]), n).ratio() > 0.75),
                                       key=lambda r: -difflib.SequenceMatcher(None, norm(r[0]), n).ratio())
        return near[:4], False

    trows = [(t["title"], groups(t.get("developer")), t) for t in titles]
    srows = [(n.split("_", 1)[-1], groups(re.sub(r"(?<=[a-z])And(?=[A-Z])", "&", n.split("_", 1)[0])), (n, d)) for n, t, d in site]
    srows2 = [(t, g, x) for (n, t, d), (_, g, x) in zip(site, srows)]
    out, unclear = [], []
    for p, _ in got:
        if not p:
            continue
        parts = p["file"][:-4].split("_")
        group = groups([x for x in parts[2:] if x != "AGA"][-1] if len(parts) > 2 else "")      # Waterproof_v1.02_Fixed_Rebels
        t, tsure = pick(p, group, trows)
        name = p["file"].split("_v")[0]
        if name in HAND and not tsure and any(x[2]["entry"] == HAND[name] for x in t):
            t, tsure = [x for x in t if x[2]["entry"] == HAND[name]], True
        want = ANSWERS.get(p["file"][:-4], ANSWERS.get(name))
        if want:
            t, tsure = [x for x in trows if x[2]["entry"] == want], True
        s, ssure = pick(p, group, srows)
        if not ssure:
            s1, ssure1 = pick(p, {SHORT.get(g, g) for g in group}, srows)
            if ssure1:
                s, ssure = s1, True
        if not ssure:
            s2, ssure2 = pick(p, group, srows2)
            if ssure2 or not s:
                s, ssure = s2, ssure2
        p["entry"] = t[0][2]["entry"] if tsure else None
        p["site"], p["site_date"] = s[0][2] if ssure else (None, None)
        p["whd"] = block(p)
        out.append(p)
        if not tsure or not ssure:
            unclear.append([p["file"], "" if tsure else " | ".join(f"{x[2]['entry']} {x[0]} ({x[2].get('developer', '')})" for x in t) or "none",
                            "" if ssure else " | ".join(x[2][0] for x in s) or "none"])
    # one package per title: the one for the title's machine (AGA or not)
    aga = {t["entry"]: bool(t.get("aga")) for t in titles}
    by = {}
    for p in out:
        if p["entry"]:
            by.setdefault(p["entry"], []).append(p)
    for e, ps in by.items():
        keep = min(ps, key=lambda p: p["aga"] != aga[e])
        for p in ps:
            if p is not keep:
                print(f"entry {e}: {keep['file']} taken, not {p['file']}")
                p["entry"] = None
        if e in REMOVE:
            print(f"entry {e} is to be removed, but has {keep['file']}")
    os.makedirs(OUT, exist_ok=True)
    json.dump(out, open(os.path.join(OUT, "whd-demos.json"), "w", encoding="utf-8"), indent=1, ensure_ascii=False)
    with open(os.path.join(OUT, "whd-demos-unclear.tsv"), "w", encoding="utf-8-sig", newline="") as f:
        f.write("package\ttitle in the list?\tpackage on whdload.de?\n" + "".join("\t".join(u) + "\n" for u in unclear))
    ent = [p["entry"] for p in out if p["entry"] is not None]
    print(f"{len(packs)} packages, {len(out)} read, {len(problems)} problems; list {len(titles)} demos, site {len(site)}")
    print(f"title sure {len(ent)} (entries used twice: {len(ent) - len(set(ent))}), title only near {sum(1 for u in unclear if u[1] and u[1] != 'none')}, no title {sum(u[1] == 'none' for u in unclear)}")
    print(f"site sure {sum(bool(p['site']) for p in out)}, only near {sum(1 for u in unclear if u[2] and u[2] != 'none')}, none {sum(u[2] == 'none' for u in unclear)}")
    for x in problems[:15]:
        print("  " + x)


if __name__ == "__main__":
    main()
