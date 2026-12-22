"""A title as a record of the master title list (docs/master-title-list-design-2026-12-07.md), and its pictures in
every size the devices show. Shared by tools/make_library.py (the whole list, once) and the web launcher (one title
added or edited).

  record_of(t, overrides, manuals)   library.build()'s title -> the record (a dict; compact() makes its line)
  media_files(t, root)               {name: bytes} for media/<section>/<NN>/<entry>/, and the record's "media"
"""
import io
import json
import os

from .. import paths

ROOT = paths.AMIGA_REPO
SCREEN = os.path.join(ROOT, "sd-staging", "esp32-card", "launcher")
ICON_S, ICON_L = 36 * 48 * 2, 72 * 96 * 2           # RGB565 icon slots in <section>.icp / .ich
PHONE_COVER, PHONE_SHOT, PHONE_Q = (600, 800), (480, 300), 75   # as the retired tools/build_phone_data.py made them
# what a record carries (library.build()'s other fields are worked out again by the clients, or not needed)
KEEP = ("title", "entry", "section", "folder", "key", "lang", "aga", "profile", "kickstart", "disks", "hdd", "options",
        "unsupported", "warn", "about", "description", "year", "publisher", "developer", "links", "added", "system")


def letter(t):
    """The letter file a title is in: its folder (0, A..Z), "_" for none."""
    f = (t.get("folder") or "").upper()
    return f if len(f) == 1 and (f.isdigit() or "A" <= f <= "Z") else "_"


KS13_PROFILES = {"A500", "A500 1MB"}       # the machines with Kickstart 1.3 (server.py PROFILES, K=0)
FFS_PROFILE = "A500+"                       # Kickstart 3.1 here, 1 MB chip, 68000


def needs_ks2(head):
    """True if a floppy starting with these bytes needs Kickstart 2.0 or later to boot (2026-12-08): "DOS" + 1-7 is
    FFS, international names or a directory cache, which 1.3 shows its insert-disk picture for; "DOS" + 0 (the old
    file system) and a game's own loader boot on any Kickstart."""
    return len(head) >= 4 and head[:3] == b"DOS" and 1 <= head[3] <= 7


def media_dir(section, entry):
    return f"media/{section}/{entry // 100:02d}/{entry}"


def compact(o):
    return json.dumps(o, ensure_ascii=False, separators=(",", ":"))


def record_of(t, overrides, manuals):
    """t: a title as web/library.py builds it (with "section", "key", "entry"); overrides: this system's machine
    choices {key: profile}; manuals: web/media/manuals/index.json."""
    from . import whdlaunch
    from . import whdupdate
    sid, e = t["section"], t["entry"]
    r = {k: t[k] for k in KEEP if k in t}
    if overrides.get(t["key"]) and not t.get("system"):
        r["machine"] = overrides[t["key"]]
    mi = manuals.get(t["key"]) if sid == "games" else None
    if mi and mi.get("source"):
        r["manual"] = {"url": mi["source"], "pages": mi["pages"], "label": mi.get("label", "")}
    elif isinstance(t.get("manual"), dict) and t["manual"].get("url"):
        r["manual"] = {k: t["manual"][k] for k in ("url", "pages", "label") if k in t["manual"]}
    if t.get("whd"):
        w = t["whd"]
        r["whd"] = {k: w[k] for k in ("title", "dir", "aga") if k in w}
        r["whd"]["launch"] = [{"label": x["label"], "slave": x["slave"], "args": x["args"],
                               "command": whdlaunch.pico_command(f"DH1:{w['dir']}", x["slave"], x["args"])}
                              for x in w["launch"]]
        ups = [u for u in w.get("update", []) if u.get("ok", True)]
        if ups:
            r["whd"]["update"] = {"adf": whdupdate.disk_path(sid, e),
                                  "slaves": [{k: u[k] for k in ("slave", "from", "to") if k in u} for u in ups]}
    return r


def _jpeg(src_bytes, box):
    from PIL import Image
    img = Image.open(io.BytesIO(src_bytes)).convert("RGB")
    img.thumbnail(box, Image.LANCZOS)
    out = io.BytesIO()
    img.save(out, "JPEG", quality=PHONE_Q, optimize=True, progressive=False)
    return out.getvalue()


def media_files(t, root=ROOT, icons=None, phone="files"):
    """A title's pictures for the card: {file name: bytes} and the record's "media" (paths relative to
    Launcher/library/). Full size from web/<t[cover|shot]>, the screens' sizes from their staged card (made by
    tools/build_esp32_card.py), the phones': phone="files" makes cover-phone.jpg / shot-phone.jpg, or a pack path
    (str) when they are bundled (make_library). icons: {(section, "icp"|"ich"): bytes of the icon file} (read once
    by the caller for many titles), else read here."""
    sid, e = t["section"], t["entry"]
    base = media_dir(sid, e)
    files, media = {}, {}
    for kind in ("cover", "shot"):
        src = t.get(kind) and os.path.join(root, "web", *t[kind].split("/"))
        if src and os.path.exists(src):
            name = kind + os.path.splitext(src)[1].lower()
            data = open(src, "rb").read()
            files[name] = data
            media[kind] = f"{base}/{name}"
            if phone == "files":
                files[f"{kind}-phone.jpg"] = _jpeg(data, PHONE_COVER if kind == "cover" else PHONE_SHOT)
                media.setdefault("phone_files", []).append(f"{kind}-phone.jpg")
    nn = os.path.join(SCREEN, sid, f"{e // 100:02d}")
    for ext, name in (("cvr", "cover-s.jpg"), ("scr", "shot-s.jpg"), ("cvh", "cover-l.jpg"), ("sch", "shot-l.jpg")):
        src = os.path.join(nn, f"{e:04d}.{ext}")
        if os.path.exists(src):
            files[name] = open(src, "rb").read()
            media.setdefault("screen", []).append(name)
    for ext, size, name in (("icp", ICON_S, "icon-s.565"), ("ich", ICON_L, "icon-l.565")):
        if icons is not None and (sid, ext) in icons:
            blob = icons[(sid, ext)][e * size:(e + 1) * size]
        else:
            p = os.path.join(SCREEN, f"{sid}.{ext}")
            blob = b""
            if os.path.exists(p):
                with open(p, "rb") as f:
                    f.seek(e * size)
                    blob = f.read(size)
        if len(blob) == size and any(blob):
            files[name] = blob
            media.setdefault("screen", []).append(name)
    if isinstance(phone, str) and phone != "files" and (t.get("cover") or t.get("shot")):
        media["phone"] = phone
    if files:
        media["stamp"] = stamp(files)
    return files, media


def stamp(files):
    """A short mark of a title's picture files: a replaced picture keeps its file names, so its record's "media" must
    change some other way for every copy (screens, phones, the web launcher) to fetch it again (2026-12-09)."""
    import hashlib
    h = hashlib.sha1()
    for name in sorted(files):
        h.update(name.encode("utf-8") + b"\0" + files[name])
    return h.hexdigest()[:10]
