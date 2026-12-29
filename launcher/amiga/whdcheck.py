"""The quick WHDLoad slave update check, from whdload.de's list of its last 500 changes: the reference for the web
launcher, Android and iOS (docs/whdload-update-check-design-2026-12-11.md). The full check (the whole weekly
archive) stays tools/refresh_whdload_installs.py.

Everything it needs is in the title list: each record's whd.title (the package name on whdload.de), whd.slaves (the
slaves on games.hdf as built), whd.updated (done since), and system.json's whdload.checked (the date the offers
are made from). It downloads only the installs that changed since then and match a game in the list.

  python tools/whdcheck.py --system amiga-1 [--send]     without --send: says what it would offer
"""
import argparse
import os
import re
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
from . import lha
from . import whdslave
from . import whdupdate

CHANGES = "https://whdload.de/new500.html"
INSTALL = "https://whdload.de/{}/{}.lha"          # "games" or "demos", package
UA = {"User-Agent": "nanomig-launcher (WHDLoad update check)"}
LINE = re.compile(r'(\d{4}-\d\d-\d\d) [^<]*<a href="(games|demos)/([^"/]+)\.lha"', re.I)
KEYS = ("slave", "from", "to")


def fetch(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60) as r:
        return r.read()


def changes(page):
    """[(date "YYYY-MM-DD", "games" or "demos", package)], newest first; and the oldest date on the page (also
    counting lines that are neither, so the page's reach is known)."""
    text = page.decode("utf-8", "replace")
    dates = re.findall(r"<LI>(\d{4}-\d\d-\d\d) ", text, re.I)
    return [(d, f.lower(), p) for d, f, p in LINE.findall(text)], (min(dates) if dates else None)


def slaves_of(files):
    """{slave name lower case: (name, bytes, readme bytes or None)} from an unpacked install ({path: bytes}); the
    slaves sit one folder down."""
    out = {}
    for path, data in files.items():
        parts = path.split("/")
        if len(parts) <= 2 and parts[-1].lower().endswith(".slave"):
            folder = "/".join(parts[:-1])
            readme = files.get((folder + "/" if folder else "") + "ReadMe")
            out.setdefault(parts[-1].lower(), (parts[-1], data, readme))
    return out


def offer(rec, files):
    """The updates a record's game gets from an install ({path: bytes}): [{slave, from, to, ok, why, sha256, data,
    readme_data}], one per slave that differs from the one on games.hdf (or the one it was last updated to)."""
    w = rec["whd"]
    done = {u.get("slave", "").lower(): u.get("to") for u in w.get("updated", []) or []}
    new = slaves_of(files)
    ours = w.get("slaves") or {}
    out = []
    for name, cur in ours.items():
        src = new.get(name.lower())
        if not src and len(ours) == 1 and len(new) == 1:   # renamed in the newer install: the only slave either side
            src = next(iter(new.values()))
        if not src:
            continue
        i = whdslave.info(src[1])
        rel = whdslave.release(i)
        if i["sha256"] == cur.get("sha256") or done.get(name.lower()) == rel:
            continue                                        # the same slave, or already updated to it
        have = done.get(name.lower()) or cur.get("release") or ""
        later = whdupdate.newer(have, rel)
        if later is False:
            continue                                        # what is installed is newer: nothing to offer
        why = ""
        if i["current_dir"].lower() != (cur.get("dir") or "").lower():
            why = (f"the new slave wants its data in '{i['current_dir'] or '(the drawer)'}', "
                   f"the installed one in '{cur.get('dir') or '(the drawer)'}'")
        elif later is None:
            why = "cannot tell from the version lines which one is newer"
        out.append({"slave": name, "from": have or "older version", "to": rel or "?", "ok": not why, "why": why,
                    "sha256": i["sha256"], "data": src[1], "readme": bool(src[2]), "readme_data": src[2]})
    return out


def plan(records, checked, page, get=fetch, say=print):
    """records: [(section, letter, entry, rev, record)]; checked: system.json's whdload.checked. Returns
    (new checked date, [(section, letter, entry, rev, new record, floppy bytes, text)]), or raises ValueError when
    the page does not reach back to `checked`."""
    lines, oldest = changes(page)
    if oldest and oldest > checked:
        raise ValueError(f"whdload.de's list of changes only goes back to {oldest}, the last check was {checked}: "
                         "use the full check (tools/refresh_whdload_installs.py)")
    by_pkg = {}
    for sec, letter, entry, rev, rec in records:
        w = rec.get("whd")
        if not isinstance(w, dict) or not w.get("slaves") or not w.get("launch"):
            continue
        # a demo's record names whdload.de's package ("site": LSD_JesusOnEs); without it there is nothing to compare
        folder, name = ("demos", w.get("site")) if sec == "demos" else ("games", w.get("title"))
        if name:
            by_pkg.setdefault((folder, name.lower()), []).append((sec, letter, entry, rev, rec))
    wanted = []
    for date, folder, pkg in lines:
        if date >= checked and (folder, pkg.lower()) in by_pkg and (folder, pkg.lower()) not in [(f, p.lower()) for f, p in wanted]:
            wanted.append((folder, pkg))
    say(f"{len(lines)} changes on whdload.de's list; {len(wanted)} since {checked} for titles in the list"
        + (": " + ", ".join(p for _, p in wanted) if wanted else ""))
    out = []
    for folder, pkg in wanted:
        files = lha.unpack(get(INSTALL.format(folder, pkg)))
        for sec, letter, entry, rev, rec in by_pkg[folder, pkg.lower()]:
            ups = offer(rec, files)
            for u in ups:
                if not u["ok"]:
                    say(f"  {pkg}: {u['slave']} {u['to']} not offered: {u['why']}")
            ups = [u for u in ups if u["ok"]]
            if not ups:
                continue
            w = rec["whd"]
            x = w["launch"][0]
            adf = whdupdate.disk(w["dir"], ups, (x["slave"], x["args"]))
            nw = {**w, "update": {"adf": whdupdate.disk_path(sec, entry),
                                  "slaves": [{k: u[k] for k in KEYS} for u in ups]}}
            text = f"{w['dir']} ({rec['title']}): " + ", ".join(f"{u['slave']} {u['from']} -> {u['to']}" for u in ups)
            out.append((sec, letter, entry, rev, {**rec, "whd": nw}, adf, text))
    newest = max((x[0] for x in lines), default=checked)
    return max(newest, checked), out


def run(card, host, send=True, say=print):
    """The whole check for one system: card is its synced cardlib.CardLib, host its Pico. With send, the floppies go
    to the card and the offers into the list, then system.json's whdload.checked moves on. Returns the offers' texts."""
    import io
    from . import ftp_put
    sysj = card.system()
    checked = (sysj.get("whdload") or {}).get("checked")
    if not checked:
        raise ValueError("the title list does not say when it was last checked (system.json whdload.checked): "
                         "run tools/refresh_whdload_installs.py --send on the PC once")
    new_checked, todo = plan(card.records(), checked, fetch(CHANGES), say=say)
    for t in todo:
        say("  new slave: " + t[6])
    if not send:
        say(f"not sent ({len(todo)} offers; checked would become {new_checked})")
        return [t[6] for t in todo]
    bad = 0
    for sec, letter, entry, rev, rec, adf, text in todo:
        path = rec["whd"]["update"]["adf"]
        f = ftp_put.connect(host)
        try:
            f.storbinary(f"STOR {path}", io.BytesIO(adf))
            ok = ftp_put.remote_size(f, path) == len(adf)
        finally:
            f.quit()
        if not ok:
            raise ValueError(f"{path} did not arrive whole on the card")
        try:
            card.put(rec, letter, rev, say=lambda *a: None)
        except Exception as e:
            bad += 1
            say(f"  not put ({e}): {text}")
    if bad:
        say(f"{bad} title(s) changed on another device meanwhile: check again")
    elif new_checked != checked:
        sysj = card.system()
        sysj["whdload"] = {**(sysj.get("whdload") or {}), "checked": new_checked}
        card.put_system(sysj, say=lambda *a: None)
    say(f"{len(todo) - bad} new slave update(s) offered; checked up to {new_checked if not bad else checked}")
    return [t[6] for t in todo]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--system", required=True)
    ap.add_argument("--send", action="store_true", help="put the floppies on the card and the offers into the list")
    args = ap.parse_args()
    import build_whdupdate_disks as bwd
    pico, card = bwd.open_card(args.system)
    try:
        run(card, pico.host, args.send)
    except ValueError as e:
        raise SystemExit(str(e))
    finally:
        pico.close()


if __name__ == "__main__":
    main()
