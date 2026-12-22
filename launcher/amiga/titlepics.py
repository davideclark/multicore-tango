"""A title's pictures in every size the devices show (as amiga-tango's tools/build_esp32_card.py and librecord.py make them).

make(rec, {"cover": bytes, "shot": bytes}) -> ({file name: bytes}, the record's "media")"""
import colorsys
import hashlib
import io
import struct
import unicodedata

from PIL import Image, ImageDraw, ImageFont

from . import librecord

ICON, ICON_L = (36, 48), (72, 96)
ICON_W, ICON_H = ICON
SIZES = {"cover": (("cover-s.jpg", (120, 160), False, 82), ("cover-l.jpg", (240, 320), True, 88)),
         "shot": (("shot-s.jpg", (240, 150), False, 82), ("shot-l.jpg", (960, 600), True, 88))}
WB_BLUE, WB_ORANGE, WB_WHITE, WB_BLACK = (0, 85, 170), (255, 136, 0), (255, 255, 255), (0, 0, 0)


def kind_of(data, what):
    """"jpg" or "png", by its contents; a damaged file is refused here."""
    try:
        with Image.open(io.BytesIO(data)) as im:
            kind = {"JPEG": "jpg", "PNG": "png"}.get(im.format)
            im.load()
    except Exception:
        kind = None
    if not kind:
        raise ValueError(f"the {what} must be a JPEG or PNG")
    return kind


def rgb565(img):
    """Raw little-endian RGB565, row by row."""
    raw = img.convert("RGB").tobytes()
    out = bytearray()
    for i in range(0, len(raw), 3):
        out += struct.pack("<H", ((raw[i] & 0xF8) << 8) | ((raw[i + 1] & 0xFC) << 3) | (raw[i + 2] >> 3))
    return bytes(out)


_PUNCT = {"‘": "'", "’": "'", "“": '"', "”": '"', "–": "-", "—": "-",
          "…": "...", "ß": "ss", "æ": "ae", "Æ": "AE", "ø": "o", "Ø": "O",
          "œ": "oe", " ": " ", chr(9): " ", chr(13): ""}


def ascii_text(s):
    """Fold to ASCII for the board's built-in font. Paths and keys keep the original."""
    if not isinstance(s, str):
        return s
    s = "".join(_PUNCT.get(c, c) for c in s)
    return unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode("ascii")


def fit(img, box):
    img = img.convert("RGB")
    img.thumbnail(box, Image.LANCZOS)
    return img


def fit_any(img, box):
    """Fit in box, enlarging when the source is smaller (screenshots are about 640x400, shown at up to 960x600)."""
    img = img.convert("RGB")
    k = min(box[0] / img.width, box[1] / img.height)
    if k > 1:
        return img.resize((max(1, round(img.width * k)), max(1, round(img.height * k))), Image.LANCZOS)
    img.thumbnail(box, Image.LANCZOS)
    return img


def icon_disk(label=""):
    """Generic floppy for entries without cover art."""
    im = Image.new("RGB", (ICON_W, ICON_H), WB_BLUE)
    d = ImageDraw.Draw(im)
    d.rectangle((3, 5, 32, 42), fill=WB_WHITE, outline=WB_BLACK)
    d.rectangle((9, 5, 26, 16), fill=WB_BLACK)               # shutter
    d.rectangle((20, 7, 24, 14), fill=WB_WHITE)
    d.rectangle((7, 24, 28, 40), fill=WB_ORANGE, outline=WB_BLACK)   # label
    if label:
        d.text((9, 28), label[:4], fill=WB_BLACK, font=ImageFont.load_default())
    return im


def icon_demo(title, group, aga, multi):
    """A demo without a picture: a floppy on a background coloured by the group, the title's initials on the label,
    a stacked edge for a multi-disk demo and a corner A for AGA. Demos of one group share a colour."""
    hue = int(hashlib.sha1(group.lower().encode("utf-8")).hexdigest()[:6], 16) % 360 / 360
    dark = tuple(int(c * 255) for c in colorsys.hsv_to_rgb(hue, 0.70, 0.50))
    light = tuple(int(c * 255) for c in colorsys.hsv_to_rgb(hue, 0.35, 0.95))
    words = [w for w in ascii_text(title).replace("-", " ").split() if any(ch.isalnum() for ch in w)]
    letters = [next(ch for ch in w if ch.isalnum()) for w in words][:2]
    if len(letters) == 1 and len(words[0]) > 1:
        letters.append(next((ch for ch in words[0][1:] if ch.isalnum()), ""))
    initials = "".join(letters).upper() or "?"
    im = Image.new("RGB", (ICON_W, ICON_H), dark)
    d = ImageDraw.Draw(im)
    if multi:
        d.rectangle((6, 44, 34, 46), fill=light)                 # a second disk behind
    d.rectangle((3, 5, 32, 42), fill=WB_WHITE, outline=WB_BLACK)
    d.rectangle((9, 5, 26, 16), fill=WB_BLACK)               # shutter
    d.rectangle((20, 7, 24, 14), fill=WB_WHITE)
    d.rectangle((7, 24, 28, 40), fill=light, outline=WB_BLACK)   # label
    d.text((9, 28), initials, fill=WB_BLACK, font=ImageFont.load_default())
    if aga:
        d.rectangle((0, 0, 8, 9), fill=WB_ORANGE)
        d.text((1, 0), "A", fill=WB_BLACK, font=ImageFont.load_default())
    return im


def _jpeg(data, box, enlarge, quality):
    out = io.BytesIO()          # baseline: the touch screens' decoder can't do progressive
    (fit_any if enlarge else fit)(Image.open(io.BytesIO(data)), box).save(out, "JPEG", quality=quality, progressive=False,
                                                                       optimize=False, subsampling=2)
    return out.getvalue()


def _icon(data, size):
    im = fit(Image.open(io.BytesIO(data)), size)
    tile = Image.new("RGB", size, WB_BLACK)
    tile.paste(im, ((size[0] - im.width) // 2, (size[1] - im.height) // 2))
    return tile


def make(rec, pics):
    base = librecord.media_dir(rec["section"], rec["entry"])
    files, media = {}, {}
    games = rec["section"] == "games"
    small = {"cover": pics.get("cover"), "shot": pics.get("shot")}
    if not games:               # demos and utilities show one picture everywhere
        small = dict.fromkeys(small, pics.get("shot") or pics.get("cover"))
    for kind in ("cover", "shot"):
        if pics.get(kind):
            name = f"{kind}.{kind_of(pics[kind], kind)}"
            files[name] = pics[kind]
            media[kind] = f"{base}/{name}"
            files[f"{kind}-phone.jpg"] = librecord._jpeg(pics[kind], librecord.PHONE_COVER if kind == "cover" else librecord.PHONE_SHOT)
            media.setdefault("phone_files", []).append(f"{kind}-phone.jpg")
        if small[kind]:
            for name, box, enlarge, quality in SIZES[kind]:
                files[name] = _jpeg(small[kind], box, enlarge, quality)
                media.setdefault("screen", []).append(name)
    if small["cover"]:
        icons = _icon(small["cover"], ICON), _icon(small["cover"], ICON_L)
    else:
        im = icon_disk() if games else icon_demo(rec["title"], rec.get("developer") or "", rec.get("aga"), len(rec["disks"]) > 1)
        icons = im, im.resize(ICON_L, Image.NEAREST)
    for name, im in zip(("icon-s.565", "icon-l.565"), icons):
        files[name] = rgb565(im)
        media.setdefault("screen", []).append(name)
    media["stamp"] = librecord.stamp(files)
    return files, media
