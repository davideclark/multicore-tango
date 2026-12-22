"""A game's manual (a PDF at the Internet Archive) as page pictures on this PC, as amiga-tango's tools/fetch_manuals.py."""
import io
import json
import os
import urllib.request

from .. import paths

PAGE_W, PAGE_MAX_H = 1200, 2400


def safe(name):
    return "".join(c if c.isalnum() or c in " -_.()'&,!" else "_" for c in name).strip()


def download(url):
    req = urllib.request.Request(url, headers={"User-Agent": "amiga-tango-manuals/1.0"})
    with urllib.request.urlopen(req, timeout=120) as r:
        return r.read()


def render(pdf_bytes, out_dir, max_pages):
    import pymupdf
    from PIL import Image
    os.makedirs(out_dir, exist_ok=True)
    for f in os.listdir(out_dir):
        if f.endswith(".jpg"):
            os.remove(os.path.join(out_dir, f))
    doc = pymupdf.open(stream=pdf_bytes, filetype="pdf")
    n = min(len(doc), max_pages)
    for i in range(n):
        page = doc[i]
        zoom = PAGE_W / page.rect.width
        if page.rect.height * zoom > PAGE_MAX_H:  # a very tall page (a fold-out): fit the height instead
            zoom = PAGE_MAX_H / page.rect.height
        pix = page.get_pixmap(matrix=pymupdf.Matrix(zoom, zoom), alpha=False)
        img = Image.open(io.BytesIO(pix.tobytes("png"))).convert("RGB")
        img.save(os.path.join(out_dir, f"{i + 1:03d}.jpg"), "JPEG", quality=85, progressive=False, subsampling=2)
    return n, len(doc)


def fetch(doc, key, pages=80):
    """doc: {"url", "label"}. Renders it, notes it in our index and returns the record's "manual"."""
    out = os.path.join(paths.AMIGA_DATA, "media", "manuals")
    rel = "/".join(safe(p) for p in key.split("/", 1))
    n, _ = render(download(doc["url"]), os.path.join(out, *rel.split("/")), pages)
    index = os.path.join(out, "index.json")
    have = {}
    if os.path.exists(index):
        with open(index, encoding="utf-8") as f:
            have = json.load(f)
    have[key] = {"label": doc["label"], "dir": rel, "pages": n, "source": doc["url"]}
    with open(index + ".tmp", "w", encoding="utf-8") as f:
        json.dump(have, f, ensure_ascii=False, indent=1)
    os.replace(index + ".tmp", index)
    return {"url": doc["url"], "pages": n, "label": doc["label"]}
