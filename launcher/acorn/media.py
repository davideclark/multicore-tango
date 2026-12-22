"""A title's picture and description.

Fetched by tools/fetch_media.py, on this PC only: web/media/ (pictures.json, pictures/, wikipedia.json).
The user's own: pictures in web/data/pictures/ (also this PC only), descriptions in web/descriptions.json (in git).
"""
import base64
import hashlib
import json
import os
import re

KINDS = {"webp": "image/webp", "png": "image/png", "jpg": "image/jpeg"}
STARTS = {"webp": b"RIFF", "png": b"\x89PNG\r\n\x1a\n", "jpg": b"\xff\xd8\xff"}
NAME = re.compile(r"[0-9a-f]{16}\.(webp|png|jpg)")


def load(*path):
    path = os.path.join(*path)
    if not os.path.exists(path):
        return {}
    with open(path, encoding="utf-8") as f:
        return json.load(f)


class Media:
    def __init__(self, here, data, old, save):
        """here: the descriptions (in git); data: the user's own pictures; old: acorn-tango's web/, for the fetched ones."""
        self.save = save
        self.fetched = load(old, "media", "pictures.json")
        self.wikipedia = load(old, "media", "wikipedia.json")
        self.own_path = os.path.join(data, "pictures.json")     # title: file name, or "" = none wanted
        self.own = load(self.own_path)
        self.about_path = os.path.join(here, "descriptions.json")
        self.about = load(self.about_path)
        self.folders = {"own": os.path.join(data, "pictures"), "fetched": os.path.join(old, "media", "pictures")}

    def picture(self, tid):
        own = self.own.get(tid)
        if own is not None:
            return f"/acorn/pic/own/{own}" if own else ""
        return f"/acorn/pic/fetched/{self.fetched[tid]}" if tid in self.fetched else ""

    def view(self, tid):
        wiki = self.wikipedia.get(tid)
        mine = self.about.get(tid)
        return {"pic": self.picture(tid), "pic_own": tid in self.own, "pic_fetched": tid in self.fetched,
                "about": mine or (wiki["text"] if wiki else ""), "about_own": bool(mine),
                "about_url": wiki["url"] if wiki and not mine else "", "about_page": wiki["title"] if wiki and not mine else ""}

    def file(self, where, name):
        """(bytes, type) of a picture, or None."""
        if where not in self.folders or not NAME.fullmatch(name):
            return None
        path = os.path.join(self.folders[where], name)
        if not os.path.exists(path):
            return None
        with open(path, "rb") as f:
            return f.read(), KINDS[name.rsplit(".", 1)[1]]

    def set_picture(self, tid, data):
        """data: a data URL = the user's own; "" = no picture; None = back to the fetched one."""
        if data:
            m = re.fullmatch(r"data:image/(?:webp|png|jpeg);base64,([A-Za-z0-9+/=]+)", str(data))
            raw = base64.b64decode(m[1]) if m else b""
            kind = next((k for k, s in STARTS.items() if raw.startswith(s)), None)
            if kind is None:
                raise ValueError("not a picture")
            data = f"{hashlib.sha1(raw).hexdigest()[:16]}.{kind}"
            os.makedirs(self.folders["own"], exist_ok=True)
            with open(os.path.join(self.folders["own"], data), "wb") as f:
                f.write(raw)
        self.own.pop(tid, None)
        if data is not None:
            self.own[tid] = data
        self.save(self.own_path, dict(sorted(self.own.items())))

    def set_about(self, tid, text):
        text = str(text).strip()[:4000]
        self.about.pop(tid, None)
        if text and text != self.wikipedia.get(tid, {}).get("text"):
            self.about[tid] = text
        self.save(self.about_path, dict(sorted(self.about.items())))
