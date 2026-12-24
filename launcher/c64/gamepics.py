"""A picture per C64 game, chosen by the user: in the card's FOLDER, as <the game's name, lower case>.<stamp>.webp, so that every launcher
has it and sees by the folder's list alone what is new (the stamp comes from the picture). A game which is removed and added again
has its picture back. Every picture is made anew here: nothing of the file sent but its pixels is kept. docs/card-format-c64.md"""
import hashlib
import io
import os
import re
import urllib.parse
import warnings

from PIL import Image, ImageOps

from .. import paths

FOLDER = "Launcher/c64/pictures"
ORIGINALS = "Launcher/c64/originals"          # the first picture of each game that was changed since
CARD_NAME = re.compile(r"(.+)\.([0-9a-f]{8})\.webp")
MOST_IN = 30 << 20
MOST_PIXELS = 60_000_000
SIDE = 960                      # the longest side kept
KINDS = ("PNG", "JPEG", "GIF", "WEBP", "BMP")


class BadPicture(RuntimeError):
    pass


def key(title):
    return urllib.parse.quote(title.lower(), safe=" !&'(),+-_")


def on_card(names):
    """The folder's file names -> {a game's key: its picture's file name}. Two launchers at once can leave two: all take the same one."""
    out = {}
    for n in sorted(names):
        m = CARD_NAME.fullmatch(n)
        if m:
            out[m[1]] = n
    return out


def cached(name):
    return os.path.join(paths.C64_DATA, "card-pictures", name)


def keep(name, data):
    p = cached(name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p + ".new", "wb") as f:
        f.write(data)
    os.replace(p + ".new", p)


def convert(title, data):
    """-> its file name on the card, and the picture as it is kept there."""
    try:
        with warnings.catch_warnings():
            warnings.simplefilter("ignore", Image.DecompressionBombWarning)
            with Image.open(io.BytesIO(data), formats=KINDS) as im:
                if im.width * im.height > MOST_PIXELS:
                    raise BadPicture("this picture is too large")
                im = ImageOps.exif_transpose(im)        # (a phone's photo lies on its side otherwise)
                im = im.convert("RGBA" if "A" in im.getbands() or "transparency" in im.info else "RGB")
    except BadPicture:
        raise
    except Exception:
        raise BadPicture("this is not a picture that can be used: choose a PNG, JPG, GIF, WebP or BMP")
    small = max(im.size) <= 400                         # a C64 screen: every pixel stays as it is
    im.thumbnail((SIDE, SIDE), Image.LANCZOS)
    out = io.BytesIO()
    im.save(out, "WEBP", **({"lossless": True} if small else {"quality": 86}))
    data = out.getvalue()
    return f"{key(title)}.{hashlib.sha1(data).hexdigest()[:8]}.webp", data
