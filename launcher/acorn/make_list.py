"""The first Acorn title list for the SD card (docs/card-format-acorn.md), from the collection and this launcher's files.

  python -m launcher.acorn.make_list            -> launcher/data/acorn/card/Launcher/acorn/ (git-ignored: it holds texts and pictures of others)
  python -m launcher.acorn.make_list --check    compares what was made with what the web launcher does for every title

Nothing is sent anywhere. It is made once: after that the list on the card is the master, and only the Pico changes it.
The titles' numbers are kept in launcher/data/acorn/numbers.json, so that a list made again gives each title the same number."""
import collections
import io
import json
import os
import struct
import sys
import time
from concurrent.futures import ProcessPoolExecutor

from .. import paths
from ..amiga import librecord, titlepics
from . import atom, instructions, library, media
from . import pico as picolink
from . import server

OUT = os.path.join(paths.ACORN_DATA, "card", "Launcher", "acorn")
NUMBERS = os.path.join(paths.ACORN_DATA, "numbers.json")
SECTIONS = ("beeb", "electron", "atom", "disks")
SCREEN = ["shot-s.jpg", "shot-l.jpg", "icon-s.565", "icon-l.565"]
NAMES = {"beeb": "BBC Micro", "master": "BBC Master", "electron": "Acorn Electron", "atom": "Acorn Atom"}
WORKERS = 6
_lib = None


def sources():
    """What the web launcher knows, read from its files (nothing is written)."""
    here = server.HERE

    def own(name):
        return media.load(here, name)
    lib = library.Library(paths.collection(), own("added.json"))
    prefs = {"favourites": [], "machines": {}, **media.load(paths.ACORN_DATA, "prefs.json")}
    pics = media.Media(here, paths.ACORN_DATA, paths.ACORN_WEB, None)
    return lib, own("notes.json"), own("controls.json"), own("tested.json"), own("added.json"), prefs, pics


def twin(tid):
    """more/disk360 and disks/disk360 are one title on the card."""
    return "disks/" + tid[5:] if tid.startswith("more/") else tid


def letter(section, title, disk):
    if section == "disks":
        n = disk // 100
        return chr(48 + n) if n < 10 else chr(55 + n)
    f = library.Library.title_letter(title)
    return "0" if f == "0-9" else f


def numbers(lib, table):
    """{title id: (section, entry)}; new titles get the numbers after the highest ever given."""
    out = {}
    for sec in ("beeb", "electron"):
        given = table.setdefault(sec, {})
        for tid in sorted(t for t, x in lib.titles.items() if x["section"] == sec):
            if tid not in given:
                given[tid] = max(given.values(), default=0) + 1
            out[tid] = (sec, given[tid])
    for tid, t in lib.titles.items():
        if t["section"] == "atom":
            out[tid] = ("atom", int(t["program"]))
        elif t["section"] in ("disks", "more"):
            out[tid] = ("disks", t["disk"])
    return out


def start_of(disk, program=None, how=None, page=None, machine=None):
    lines, boot = server.start_lines(disk, program, how, page, machine)
    return {"type": lines, **({"shift": True} if boot else {})}


def ready_line(disk, f):
    """The sixth item of a file whose start isn't the usual rule."""
    if f["basic"] and (disk["n"], f["name"]) in server.SKIP_LINE_0:
        return server.start_lines(disk, f["name"], "chain", server.file_page(f))[0]
    return None


def _open():
    global _lib
    _lib = library.Library(paths.collection(), media.load(server.HERE, "added.json"))


def _texts(ids):
    """The instructions on the disks, as server.instructions() finds them."""
    out = {}
    for tid in ids:
        t = _lib.titles[tid]
        d = _lib.disks[t["disk"]]
        sides = [d] + [_lib.disks[n] for n in (d.get("first"), d.get("second")) if n is not None]
        on = {s["n"] for s in sides}
        others = [o["title"] for o in _lib.titles.values() if o["disk"] in on and o["id"] != tid and o["section"] in ("beeb", "electron")]
        text = instructions.find(paths.collection(), sides, t, others)
        if text:
            out[tid] = text
    return out


def _picture(path):
    """One picture in the sizes of the screens and phones; the same sizes and names as the Amiga's screenshots."""
    with open(path, "rb") as f:
        data = f.read()
    files = {"shot-phone.jpg": librecord._jpeg(data, librecord.PHONE_SHOT)}
    for name, box, enlarge, quality in titlepics.SIZES["shot"]:
        files[name] = titlepics._jpeg(data, box, enlarge, quality)
    files["icon-s.565"] = titlepics.rgb565(titlepics._icon(data, titlepics.ICON))
    files["icon-l.565"] = titlepics.rgb565(titlepics._icon(data, titlepics.ICON_L))
    return path, data, files


def system():
    """What each launcher needs to start a title: the web launcher's own values."""
    machines = {}
    for m in picolink.MACHINES:
        machines[m] = {"name": NAMES[m], "boot": server.BOOT_WAIT[m], "line": server.LINE_WAIT[m],
                       "reset": "full" if m in server.FULL_RESET else "break", "disks": m in server.DISK_MACHINES,
                       "copro_off": m in server.COPRO, "grouped_keys": m in ("beeb", "master"),
                       "key_pause": 0.04 if m == "electron" else 0,
                       "keys": {ch: list(k) for ch, k in picolink.KEYS[m].items()}}
    return {"format": 1, "profiles": list(picolink.MACHINES), "full_reset_wait": server.FULL_RESET_WAIT, "din_wait": server.DIN_WAIT,
            "pad_port": server.PAD_PORT, "machines": machines}


def own_picture(pics, tid):
    """(the picture shown, the original it replaced), as paths; ("", None) = the user wants none."""
    fetched = pics.fetched.get(tid) and os.path.join(pics.folders["fetched"], pics.fetched[tid])
    own = pics.own.get(tid)
    if own is None:
        return fetched, None
    return (os.path.join(pics.folders["own"], own) if own else ""), fetched


def write(rel, data):
    p = os.path.join(OUT, *rel.split("/"))
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode("utf-8"))


def pack(entries):
    head = librecord.compact({"files": index(entries)}).encode()
    return b"RNPACK1\n" + struct.pack(">I", len(head)) + head + b"".join(d for _, d in entries)


def index(entries):
    at, out = 0, {}
    for name, d in entries:
        out[name] = [at, len(d)]
        at += len(d)
    return out


def merged(table, tid, lib):
    """A value kept for a title; for a disk, what was kept for either of its two old names."""
    if tid in table:
        return table[tid]
    if tid.startswith("disks/") and "more/" + tid[6:] in lib.titles:
        return table.get("more/" + tid[6:])
    return None


def records(lib, notes, controls, tested, added, prefs, pics, nums, texts):
    for tid, t in lib.titles.items():
        if t["section"] == "more":
            continue
        sec, entry = nums[tid]
        fold = letter(sec, t["title"], t["disk"])
        r = {"title": t["title"], "entry": entry, "section": sec, "folder": fold, "key": tid}
        if t["publisher"]:
            r["publisher"] = t["publisher"]
        r["profile"] = t["machine"]
        machine = merged(prefs["machines"], tid, lib)
        if machine and machine != t["machine"]:
            r["machine"] = machine
        if sec == "atom":
            r.update(genre=t["genre"], collections=t["collections"],
                     start={"type": [f"*CWD {atom.FOLDER}", f"*RUN {t['program']}"]})
        else:
            d = lib.disks[t["disk"]]
            if sec == "disks":
                r["name"], r["opt"] = d["name"], d["opt"]
                if "more/" + tid[6:] in lib.titles:
                    r["more"] = True
                for side in ("first", "second"):
                    if d.get(side) is not None:
                        r[side] = d[side]
                r["files"] = []
                for f in d["files"]:
                    line = ready_line(d, f)
                    r["files"].append([f["name"], f["size"], f["load"], f["exec"], int(bool(f["basic"]))] + ([line] if line else []))
            else:
                r["disk"] = t["disk"]
            r["start"] = start_of(d, t["program"], t["how"], t["page"])
            e = start_of(d, t["program"], t["how"], t["page"], "electron")
            if e != r["start"]:
                r["start_electron"] = e
        for name, table in (("notes", notes), ("controls", controls), ("tested", tested), ("about", pics.about)):
            v = merged(table, tid, lib)
            if v:
                r[name] = v
        w = merged(pics.wikipedia, tid, lib)
        if w:
            r["wiki"] = {k: w[k] for k in ("text", "title", "url")}
        text = texts.get(tid) or texts.get("more/" + tid[6:] if sec == "disks" else "")
        if text:
            r["instructions"] = text
        if t.get("added"):
            a = added[str(t["disk"])]
            r["added"] = {"file": a["file"], "day": a["day"]}
        yield tid, r


def picture_of(pics, tid, lib):
    alt = "more/" + tid[6:]
    if tid.startswith("disks/") and alt in lib.titles and tid not in pics.own and (alt in pics.own or tid not in pics.fetched):
        tid = alt
    return own_picture(pics, tid)


def make():
    t0 = time.time()
    if os.path.exists(OUT):
        sys.exit(f"{OUT} is there already: move it away first (nothing is overwritten)")
    lib, notes, controls, tested, added, prefs, pics = sources()
    table = media.load(NUMBERS)
    nums = numbers(lib, table)
    server.Launcher.save(NUMBERS, table)
    ids = [i for i, t in lib.titles.items() if t["disk"] is not None]
    shown = {i: picture_of(pics, i, lib) for i, t in lib.titles.items() if t["section"] != "more"}
    paths_ = sorted({p for p, _ in shown.values() if p})
    with ProcessPoolExecutor(WORKERS, initializer=_open) as ex:
        texts = {}
        jobs = [ex.submit(_texts, ids[k::24]) for k in range(24)]
        made = {p: (d, f) for p, d, f in ex.map(_picture, paths_, chunksize=8)}
        for j in jobs:
            texts.update(j.result())
    files, packs, n, size = {}, collections.defaultdict(list), collections.Counter(), collections.Counter()
    for tid, r in records(lib, notes, controls, tested, added, prefs, pics, nums, texts):
        sec, entry, fold = r["section"], r["entry"], r["folder"]
        path, first = shown[tid]
        if path:
            data, sizes = made[path]
            ext = path.rsplit(".", 1)[1]
            base = librecord.media_dir(sec, entry)
            pictures = {f"shot.{ext}": data, **{k: v for k, v in sizes.items() if k != "shot-phone.jpg"}}
            m = {"shot": f"{base}/shot.{ext}", "phone": f"packs/{sec}/{fold}.pack", "screen": SCREEN}
            if first:
                with open(first, "rb") as f:
                    pictures["first." + first.rsplit(".", 1)[1]] = f.read()
                m["first"] = True
            m["stamp"] = librecord.stamp(pictures)
            for name, d in pictures.items():
                write(f"{base}/{name}", d)
                size[name.split(".")[0]] += len(d)
            packs[sec, fold].append((f"{sec}/{entry}/shot-phone.jpg", sizes["shot-phone.jpg"]))
            r["media"] = m
            n["pictures"] += 1
        elif path == "":
            r["media"] = {"none": True, **({"first": True} if first else {})}
            if first:
                with open(first, "rb") as f:
                    write(f"{librecord.media_dir(sec, entry)}/first.{first.rsplit('.', 1)[1]}", f.read())
        line = librecord.compact(r)
        if len(line.encode()) > 32000:
            raise ValueError(f"{tid}: {len(line)} characters, more than the Pico takes")
        files.setdefault((sec, fold), []).append((r["title"].lower(), entry, line))
        n[sec] += 1
        for k in ("notes", "controls", "tested", "machine", "wiki", "instructions", "start_electron", "more", "added"):
            n[k] += k in r
    for (sec, fold), entries in packs.items():
        write(f"packs/{sec}/{fold}.pack", pack(sorted(entries)))
        size["packs"] += sum(len(d) for _, d in entries)
    for (sec, fold), lines in files.items():
        write(f"{sec}/{fold}.txt", "".join(f"{e}\t1\t{x}\n" for _, e, x in sorted(lines)))
    top = collections.Counter()
    for (sec, _), lines in files.items():
        top[sec] = max(top[sec], max(e for _, e, _ in lines))
    write("system.json", librecord.compact(system()) + "\n")
    write("next.txt", "".join(f"{s} {top[s] + 1}\n" for s in SECTIONS))
    write("changes.log", "1 init\n")
    favs = list(dict.fromkeys("%s/%d" % nums[f] for f in prefs["favourites"] if f in nums))
    write("favorites.txt", "".join(f + "\n" for f in favs))
    os.makedirs(os.path.join(OUT, "incoming"), exist_ok=True)
    write("version.txt", "1\n" + "".join(f"{s}/{f} 1\n" for s, f in sorted(files)) + "system 1\n")
    print(dict(n), "favourites", len(favs))
    print({k: f"{v / 1e6:.1f} MB" for k, v in size.items()})
    print("problems of the collection's own menus:", len(lib.problems), f"- {time.time() - t0:.0f} s")


def check():
    """Every title the web launcher has, against its record: what Play would type, the texts, controls and pictures."""
    lib, notes, controls, tested, added, prefs, pics = sources()
    nums = numbers(lib, media.load(NUMBERS))
    recs, bad = {}, []

    def say(what):
        bad.append(what)
    with open(os.path.join(OUT, "version.txt")) as f:
        keys = [x.split()[0] for x in f.read().splitlines()[1:]]
    for key in keys:
        if key == "system":
            continue
        sec, fold = key.split("/")
        with open(os.path.join(OUT, sec, fold + ".txt"), encoding="utf-8", newline="\n") as f:
            for line in f:
                e, rev, body = line.rstrip("\n").split("\t", 2)
                r = json.loads(body)
                if (r["section"], r["folder"], r["entry"], rev) != (sec, fold, int(e), "1") or (sec, int(e)) in recs:
                    say(f"{key}: {e}")
                recs[sec, int(e)] = r
    on_card = {tuple(nums[i]) for i in lib.titles}
    if set(recs) != on_card:
        say(f"titles: {len(recs)} records, {len(on_card)} expected")
    packs = {}
    with open(os.path.join(OUT, "system.json"), encoding="utf-8") as f:
        sysj = json.load(f)
    size = os.path.getsize(os.path.join(OUT, "system.json"))
    if size > 8000:
        say(f"system.json: {size} bytes")
    checked = collections.Counter()
    for tid, t in lib.titles.items():
        r = recs.get(tuple(nums[tid]))
        if r is None:
            continue
        # a disk with two old names: what was kept under either of them
        pair = [x for x in (tid, "disks/" + tid[5:] if tid.startswith("more/") else "more/" + tid[6:] if tid.startswith("disks/") else "")
                if x in lib.titles]

        def kept(table):
            return next((table[x] for x in pair if table.get(x)), None)
        if r["title"] != t["title"] or r.get("publisher", "") != t["publisher"]:
            say(f"{tid}: title or publisher")
        for machine in picolink.MACHINES if t["disk"] is not None else ("atom",):
            if t["disk"] is None:
                want = [f"*CWD {atom.FOLDER}", f"*RUN {t['program']}"], False
            elif machine == "atom":
                continue
            else:
                want = server.start_lines(lib.disks[t["disk"]], t["program"], t["how"], t["page"], machine)
            s = r.get("start_electron", r["start"]) if machine == "electron" else r["start"]
            if (s["type"], s.get("shift", False)) != (want[0], want[1]):
                say(f"{tid} on the {machine}: {s} / {want}")
            checked["starts"] += 1
            for ch in "".join(s["type"]).upper():
                if ch not in sysj["machines"][machine]["keys"]:
                    say(f"{tid}: no key for {ch!r} on the {machine}")
        if (r.get("notes"), r.get("controls"), r.get("tested")) != (kept(notes), kept(controls), kept(tested)):
            say(f"{tid}: notes, controls or tested")
        if r.get("machine", r["profile"]) != (kept(prefs["machines"]) or t["machine"]):
            say(f"{tid}: machine")
        w = kept(pics.wikipedia)
        if r.get("about") != kept(pics.about) or (r.get("wiki") or {}).get("text") != (w or {}).get("text"):
            say(f"{tid}: description")
        if r["section"] == "disks":
            d = lib.disks[t["disk"]]
            if [x[:5] for x in r["files"]] != [[f["name"], f["size"], f["load"], f["exec"], int(bool(f["basic"]))] for f in d["files"]]:
                say(f"{tid}: files")
            checked["files"] += len(r["files"])
        path = picture_of(pics, twin(tid), lib)[0]
        m = r.get("media") or {}
        if bool(path) != bool(m.get("shot")):
            say(f"{tid}: picture")
        elif path:
            with open(path, "rb") as a, open(os.path.join(OUT, *m["shot"].split("/")), "rb") as b:
                if a.read() != b.read():
                    say(f"{tid}: another picture")
            for name in m["screen"]:
                if not os.path.getsize(os.path.join(OUT, *librecord.media_dir(r["section"], r["entry"]).split("/"), name)):
                    say(f"{tid}: {name}")
            if m["phone"] not in packs:
                with open(os.path.join(OUT, *m["phone"].split("/")), "rb") as f:
                    raw = f.read()
                length = struct.unpack(">I", raw[8:12])[0]
                packs[m["phone"]] = json.loads(raw[12:12 + length])["files"], raw[12 + length:]
            idx, body = packs[m["phone"]]
            at, count = idx[f"{r['section']}/{r['entry']}/shot-phone.jpg"]
            im = titlepics.Image.open(io.BytesIO(body[at:at + count]))
            im.load()
            if im.width > librecord.PHONE_SHOT[0] or im.height > librecord.PHONE_SHOT[1]:
                say(f"{tid}: phone picture {im.size}")
            checked["pictures"] += 1
    for name, table in (("notes", notes), ("controls", controls), ("tested", tested), ("machines", prefs["machines"])):
        lost = [x for x in table if x not in lib.titles]
        if lost:
            say(f"{name}: no such title: {lost}")
    with open(os.path.join(OUT, "favorites.txt")) as f:
        favs = f.read().split()
    if set(favs) != {"%s/%d" % nums[x] for x in prefs["favourites"] if x in nums} or not all(x in nums for x in prefs["favourites"]):
        say("favourites")
    print(len(recs), "records,", dict(checked), "favourites", len(favs), "system.json", size, "bytes")
    print(f"{len(bad)} differences" if bad else "ALL THE SAME", *bad[:20], sep="\n")
    return not bad


if __name__ == "__main__":
    if "--check" in sys.argv:
        sys.exit(0 if check() else 1)
    make()
