"""A picture per C64 game, chosen by the user: kept on this PC (never on the card), by the game's name, so that a game which is
removed and added again has its picture back. Every picture is made anew here: nothing of the file sent but its pixels is kept."""
import io
import os
import urllib.parse
import warnings

from PIL import Image, ImageOps

from .. import paths

MOST_IN = 30 << 20
MOST_PIXELS = 60_000_000
SIDE = 960                      # the longest side kept
KINDS = ("PNG", "JPEG", "GIF", "WEBP", "BMP")


class BadPicture(RuntimeError):
    pass


def path(title):
    return os.path.join(paths.C64_DATA, "pictures", urllib.parse.quote(title.lower(), safe=" !&'(),+-_") + ".webp")


def version(title):
    """Changes with the picture; 0: none."""
    try:
        return os.stat(path(title)).st_mtime_ns // 1000000
    except OSError:
        return 0


def save(title, data):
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
    p = path(title)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    im.save(p + ".new", "WEBP", **({"lossless": True} if small else {"quality": 86}))
    os.replace(p + ".new", p)


def load(title):
    try:
        with open(path(title), "rb") as f:
            return f.read()
    except OSError:
        return None


def remove(title):
    try:
        os.remove(path(title))
    except FileNotFoundError:
        pass
