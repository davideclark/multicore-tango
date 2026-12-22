#!/usr/bin/env python3
"""Fetch cover art, a screenshot and a description for catalog games from OpenRetro.

OpenRetro (openretro.org) has no API, so this reads its public pages: the
per-letter index (/browse/amiga/<letter>) to find a game, then the game page
for its cover, screenshots, description, year, publisher and developer.
Titles are matched after normalising both sides (case, punctuation,
"Name, The"). Polite: one request per second, index pages fetched once.

Writes <out>/media/<slug>/cover.jpg + shot.jpg and <out>/media.json keyed
"folder/title" like overrides.json. Re-runnable: games already in
media.json are skipped. For personal use only; the art and text belong to
their owners.

  python fetch_media.py web/catalog.json web --titles "Xenon 2 - Megablast" "Lemmings"
"""
import argparse
import difflib
import html
import json
import os
import re
import sys
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request

BASE = "https://openretro.org"
MANUALS = "amiga_games_manual"            # Internet Archive item, one zip per document
ARCHIVE = "https://archive.org"
LINK_SITES = {"hol.abime.net/": "Hall of Light", "lemonamiga.com": "Lemon Amiga",
              "mobygames.com": "MobyGames", "wikipedia.org": "Wikipedia"}
DOC_WORDS = {"manual", "quick", "reference", "card", "comic", "guide", "hint", "hints", "codes", "code",
             "copy", "map", "maps", "instructions", "booklet", "solution", "technical", "supplement",
             "addendum", "poster", "installation", "keyboard", "player", "players", "data", "user"}
LANGS = r"(?:ENG|EN|DE|FR|IT|ES|NL|DK|SE|PL|PT|FI|NO)"
EDITION_WORDS = {"deluxe", "special", "edition", "professional", "pro", "trilogy", "collection", "enhanced"}
ROMAN = {"i": "1", "ii": "2", "iii": "3", "iv": "4", "v": "5", "vi": "6", "vii": "7", "viii": "8"}
AGENT = "amiga-tango/1.0 (personal game launcher; one request per second)"
DELAY = 1.0
_last = [0.0]


def get(url):
    """Fetch politely; retry rate limits, server errors and timeouts with backoff."""
    for attempt, backoff in enumerate((10, 30, 120, 300, None)):
        wait = _last[0] + DELAY - time.monotonic()
        if wait > 0:
            time.sleep(wait)
        req = urllib.request.Request(url, headers={"User-Agent": AGENT})
        try:
            with urllib.request.urlopen(req, timeout=30) as r:
                data = r.read()
            _last[0] = time.monotonic()
            return data
        except urllib.error.HTTPError as e:
            _last[0] = time.monotonic()
            if e.code != 429 and e.code < 500 or backoff is None:
                raise
            retry_after = e.headers.get("Retry-After", "")
            backoff = max(backoff, int(retry_after)) if retry_after.isdigit() else backoff
            print(f"    HTTP {e.code} for {url}; retrying in {backoff}s", flush=True)
        except (urllib.error.URLError, TimeoutError, ConnectionError) as e:
            _last[0] = time.monotonic()
            if backoff is None:
                raise
            print(f"    {e} for {url}; retrying in {backoff}s", flush=True)
        time.sleep(backoff)


def fold(text):
    """ASCII the way our file names spell it: Glücksrad -> Gluecksrad, Alien³ -> Alien3."""
    for a, b in (("ä", "ae"), ("ö", "oe"), ("ü", "ue"), ("Ä", "Ae"), ("Ö", "Oe"), ("Ü", "Ue"), ("ß", "ss")):
        text = text.replace(a, b)
    return "".join(c for c in unicodedata.normalize("NFKD", text) if not unicodedata.combining(c))


def norm(title, brackets=False):
    """Comparison form of a title; bracketed tags ([AGA], (Virgin)) dropped unless brackets."""
    t = fold(title) if brackets else re.sub(r"\[[^\]]*\]|\([^)]*\)", " ", fold(title))
    # "Bard's Tale II, The - The Destiny Knight" -> "The Bard's Tale II - ..."
    t = re.sub(r"^(.*?), (the|a|an|le|la|les|der|die|das)( - .*)?$", r"\2 \1\3", t.strip(), flags=re.I)
    t = t.lower().replace("&", " and ").replace("$", "s")
    t = re.sub(r"[^a-z0-9]+", " ", t)
    return re.sub(r"^(the|a|an) ", "", t).strip()


def norm_num(title, brackets=False):
    """norm() with roman numerals as digits: Xenon II == Xenon 2."""
    return " ".join(ROMAN.get(w, w) for w in norm(title, brackets).split())


def keys(title):
    return {norm_num(title), norm_num(title, brackets=True)}


def similar(a, b):
    """Two normalised titles that are the same game spelt differently, but never
    a different number (Jet Set Willy 3 != Jet Set Willy II) or a near-miss
    word (Fireball != Furball)."""
    # years and versions don't make a different game: Paris Dakar 1990, Femme Fatale v2.0
    a, b = (re.sub(r"\b(19\d\d|v\d+( \d+)?)\b", " ", s).split() for s in (a, b))
    if re.findall(r"\d+", " ".join(a)) != re.findall(r"\d+", " ".join(b)):
        return False
    if "".join(a) == "".join(b) or sorted(a) == sorted(b):
        return True
    # one title is the other with a word or two added, in order:
    # Hoyle's Official Book of Games == Hoyle Book of Games
    short, long_ = sorted((a, b), key=len)
    rest = iter(long_)
    if len(long_) - len(short) <= 2 and all(w in rest for w in short):
        extra = list(long_)
        for w in short:
            extra.remove(w)
        if len(short) >= 3 or set(extra) <= EDITION_WORDS:
            return True
    return difflib.SequenceMatcher(None, " ".join(a), " ".join(b)).ratio() >= 0.9


def manual_list():
    data = json.loads(get(f"{ARCHIVE}/metadata/{MANUALS}"))
    return [f["name"] for f in data["files"] if f["name"].lower().endswith(".zip")]


def doc_label(name):
    """('Manual (US version)', True) for 'Lemmings (US version) - Manual-ENG.zip':
    document type, the edition tags in the name, other languages if any, and
    whether there is an English version."""
    parts = name[:-4].split(" - ")
    m = re.match(rf"^(.*?)-?({LANGS}(?:-{LANGS})*)$", parts[-1])
    if not m:
        return parts[-1], False
    doc = m.group(1).strip() or (parts[-2] if len(parts) > 1 else "Document")
    langs = m.group(2).split("-")
    notes = re.findall(r"\(([^)]+)\)", " - ".join(parts[:-1] if m.group(1).strip() else parts[:-2]))
    notes += [w for w in ("CD32", "CDTV") if re.search(rf"\b{w}\b", name) and w not in notes]
    if langs != ["ENG"] and langs != ["EN"]:
        notes.append("/".join(langs) if len(langs) <= 2 else "multilingual")
    label = f"{doc} ({', '.join(notes)})" if notes else doc
    return label, any(l in ("ENG", "EN") for l in langs)


def manuals_for(game, names):
    """Manual zips for a game: the name must be the game's title (full, or
    main title without subtitle) followed only by a document type, so
    'Lemmings' never takes 'Lemmings 2 - Manual'."""
    titles = {norm_num(game["title"]), norm_num(re.split(r" - ", game["title"])[0])}
    hits = []
    for n in names:
        doc, english = doc_label(n)
        if not english:
            continue
        nn = norm_num(n[:-4])
        for t in titles:
            if nn.startswith(t + " "):
                rest = nn[len(t) + 1:].split()
                if rest and rest[0] == "1" and not re.search(r"\d$", t):
                    rest = rest[1:]                     # "Shadow of the Beast 1" == "Shadow of the Beast"
                if rest and rest[0] in ("cd32", "cdtv"):
                    rest = rest[1:]                     # "Speedball 2 CD32 - Manual": an edition, not a sequel
                if rest and (rest[0] in DOC_WORDS or rest[0] in ("eng", "en")):
                    hits.append((n, doc))
                    break
    # floppy editions first, plain manuals before other documents
    hits.sort(key=lambda h: (bool(re.search(r"cd32|cdtv", h[0], re.I)), "another" in h[0].lower(),
                             not h[1].startswith("Manual"), "(" in h[1], h[0]))
    return hits


def pdf_in_zip(zip_name):
    """Direct link to the PDF inside an Archive zip (the Archive serves zip members)."""
    base = f"{ARCHIVE}/download/{MANUALS}/{urllib.parse.quote(zip_name)}/"
    page = get(base).decode("utf-8", "replace")
    pdfs = re.findall(r'href="[^"]*/([^"/]+\.pdf)"', page, re.I)
    return base + pdfs[0] if pdfs else None


def wikipedia_summary(url):
    title = url.rstrip("/").split("/wiki/")[-1]
    data = json.loads(get(f"https://en.wikipedia.org/api/rest_v1/page/summary/{title}"))
    return data.get("extract") if data.get("type") == "standard" else None


def text(fragment):
    return html.unescape(re.sub(r"<[^>]+>", "", fragment)).strip()


_index = {}
try:                    # hand-checked "our title": "OpenRetro title" for names no rule matches
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "media_aliases.json"), encoding="utf-8") as _f:
        ALIASES = json.load(_f)
except FileNotFoundError:
    ALIASES = {}


def index(letter):
    """[(title, path)] for one OpenRetro browse page."""
    key = letter.lower() if letter.isalpha() else "0"
    if key not in _index:
        # unpublished=1: OpenRetro leaves "unpublished" entries (e.g. the whole Time Runners series, Brian Lara's
        # Cricket) off its letter pages unless asked; they have the same pages and pictures
        page = get(f"{BASE}/browse/amiga/{key}?unpublished=1").decode("utf-8", "replace")
        _index[key] = [(text(t), p) for p, t in re.findall(
            r'<a href="(/(?:amiga|game)/[^"]+)"[^>]*>.*?</a></div>([^<]+)<span', page, re.S)]
    return _index[key]


def find(game):
    """Return (path, openretro_title, exact) or None."""
    entries = index(game["folder"])
    # OpenRetro files "The Ancient Art of War in the Skies" under A: look there too
    rest = re.match(r"(?i)the\s+(\w)", game["title"])
    if rest and rest.group(1).lower() != game["folder"][:1].lower():
        entries = entries + index(rest.group(1))
    alias = ALIASES.get(game["title"])
    if alias:
        found = [(t, p) for t, p in entries if t == alias]
        if found:
            return found[0][1], found[0][0], True
        print(f"    alias {alias!r} not in the OpenRetro index", flush=True)
    want = norm_num(game["title"])
    wants = keys(game["title"])
    aga = game.get("aga", False)
    exact = [(t, p) for t, p in entries if keys(t) & wants]
    if exact:
        # prefer the [AGA] variant for AGA games and the plain one otherwise
        exact.sort(key=lambda tp: ("aga" in tp[0].lower()) != aga)
        return exact[0][1], exact[0][0], True
    # main titles only: our names often carry a subtitle the database leaves
    # out ("Battle Squadron - The Destruction of the Barrax Empire!"); of
    # several, the plain title (the original, not a sequel's subtitle), else
    # the one closest to the full title
    main = norm_num(re.split(r" - ", game["title"])[0])
    mains = [(t, p) for t, p in entries if norm_num(re.split(r": | - ", t)[0]) == main]
    if mains:
        mains.sort(key=lambda tp: (norm_num(tp[0]) != main,
                                   -difflib.SequenceMatcher(None, want, norm_num(tp[0])).ratio()))
        return mains[0][1], mains[0][0], False
    close = [(t, p) for t, p in entries if similar(want, norm_num(t))]
    if close:
        close.sort(key=lambda tp: -difflib.SequenceMatcher(None, want, norm_num(tp[0])).ratio())
        return close[0][1], close[0][0], False
    return None


def scrape(path):
    page = get(BASE + path).decode("utf-8", "replace")
    info = {k.strip().lower(): text(v) for k, v in
            re.findall(r'<div class="game-info-row"><span>([^<:]+):</span>(.*?)</div>', page)}
    cover = re.search(r'<img src="/image/([0-9a-f]+)\?[^"]*" alt="front image"', page)
    shots = re.findall(r'<a href="/image/([0-9a-f]+)\?s=2x" data-rel=', page)
    about = re.search(r"<div class='game-about'>(.*?)</div>", page, re.S)
    paras = [text(p) for p in re.findall(r"<p>(.*?)</p>", about.group(1), re.S)] if about else []
    links = {}
    for href in re.findall(r'<a href="(https?://[^"]+)"><img src=/images/link_', page):
        for marker, site in LINK_SITES.items():
            if marker in href and site not in links and not href.endswith("/review"):
                links[site] = href.replace("http://", "https://", 1)
    return {
        "links": links,
        "year": info.get("year"),
        "publisher": info.get("publisher"),
        "developer": info.get("developer"),
        "description": "\n\n".join(p for p in paras if p),
        # an all-zero id is OpenRetro's "no picture" placeholder (a blank box), not a cover
        "cover_id": cover.group(1) if cover and cover.group(1).strip("0") else None,
        "shot_id": next((s for s in shots if s.strip("0")), None),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("catalog", help="catalog.json")
    ap.add_argument("out", help="folder for media.json and media/ (the web folder)")
    ap.add_argument("--titles", nargs="+", help="only these catalog titles")
    ap.add_argument("--limit", type=int, help="only the first N games")
    ap.add_argument("--refresh", action="store_true", help="fetch again even if already in media.json")
    ap.add_argument("--recheck", action="store_true",
                    help="match approximate entries again and re-fetch those that now match differently")
    args = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")       # titles and manual names aren't all cp1252

    with open(args.catalog, encoding="utf-8") as f:
        games = [g for g in json.load(f)["games"] if g["lang"] == "en"]
    if args.titles:
        wanted = set(args.titles)
        games = [g for g in games if g["title"] in wanted]
        missing = wanted - {g["title"] for g in games}
        if missing:
            print("not in catalog:", ", ".join(sorted(missing)))
    if args.limit:
        games = games[:args.limit]

    db_path = os.path.join(args.out, "media.json")
    try:
        with open(db_path, encoding="utf-8") as f:
            db = json.load(f)
    except FileNotFoundError:
        db = {}

    manual_names = manual_list()
    print(f"{len(manual_names)} documents in the {MANUALS} collection")

    failed = []
    for g in games:
        key = f"{g['folder']}/{g['title']}"
        if key in db and not args.refresh:
            if not (args.recheck and db[key].get("match", "").startswith("approx")):
                continue
            hit = find(g)
            if hit and BASE + hit[0] == db[key].get("source"):
                continue
        try:
            fetch_game(g, key, db, db_path, manual_names, args.out)
        except Exception as e:                      # one bad page must not end a long run
            print(f"  FAILED {g['title']}: {e!r}", flush=True)
            failed.append(g["title"])
    print(f"{len(db)} games in {db_path}")
    if failed:
        print(f"{len(failed)} failed (re-run to retry): {', '.join(failed)}")


def fetch_game(g, key, db, db_path, manual_names, out):
    entry, match = {}, "not on OpenRetro"
    hit = find(g)
    if hit:
        path, or_title, exact = hit
        match = "exact" if exact else f"APPROX -> {or_title}"
        m = scrape(path)
        slug = path.rstrip("/").split("/")[-1]
        folder = os.path.join(out, "media", slug)
        os.makedirs(folder, exist_ok=True)
        entry = {"source": BASE + path, "match": "exact" if exact else f"approximate: {or_title}",
                 "year": m["year"], "publisher": m["publisher"], "developer": m["developer"],
                 "description": m["description"], "links": m["links"]}
        for name, img_id, query in (("cover", m["cover_id"], "w=200&h=266&t=lbcover&f=jpg"),
                                    ("shot", m["shot_id"], "s=2x")):
            if img_id:
                data = get(f"{BASE}/image/{img_id}?{query}")
                ext = "png" if data[:4] == b"\x89PNG" else "jpg"
                with open(os.path.join(folder, f"{name}.{ext}"), "wb") as f:
                    f.write(data)
                entry[name] = f"media/{slug}/{name}.{ext}"

    # no OpenRetro description: Wikipedia's summary, via OpenRetro's exact link
    wiki = entry.get("links", {}).get("Wikipedia")
    if not entry.get("description") and wiki:
        try:
            summary = wikipedia_summary(wiki)
        except (urllib.error.URLError, ValueError):
            summary = None
        if summary:
            entry["description"] = summary
            entry["description_source"] = wiki

    docs = []
    for zip_name, label in manuals_for(g, manual_names)[:4]:
        url = pdf_in_zip(zip_name)
        if url:
            docs.append({"label": label, "url": url})
    if docs:
        entry["manuals"] = docs

    if not entry:
        print(f"  nothing found  {g['title']}", flush=True)
        if db.pop(key, None) is None:          # drop a match that no longer holds
            return
    else:
        db[key] = entry
        desc = "desc (Wikipedia)" if entry.get("description_source") else ("desc" if entry.get("description") else "NO desc")
        print(f"  {g['title']}: {match}; {'cover' if 'cover' in entry else 'no cover'}, {desc}, "
              f"manuals: {', '.join(d['label'] for d in docs) or 'none'}", flush=True)
    tmp = db_path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(db, f, indent=1, ensure_ascii=False, sort_keys=True)
    os.replace(tmp, db_path)


if __name__ == "__main__":
    main()
