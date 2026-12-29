"""The first page's logos as RGB565 on their tile's colour, at the 10" screen's size (LOGO_W, LOGO_H in main/ui_multi.inl).
Also the private Acorn logo into own/ (git-ignored) where this PC has one. Needs Pillow."""
import os, struct
from PIL import Image

W, H = 352, 144
TILES = {"amiga": (0x00, 0x55, 0xAA), "acorn": (0x1F, 0x8F, 0x50), "c64": (0x6A, 0x45, 0xC0)}
here = os.path.dirname(os.path.abspath(__file__))
root = os.path.join(here, "..", "..")


def make(png, colour, out):
    im = Image.open(png).convert("RGBA")
    k = min(W / im.width, H / im.height)
    im = im.resize((round(im.width * k), round(im.height * k)), Image.LANCZOS)
    tile = Image.new("RGBA", (W, H), colour + (255,))
    tile.alpha_composite(im, ((W - im.width) // 2, (H - im.height) // 2))
    px = [(r >> 3) << 11 | (g >> 2) << 5 | b >> 3 for r, g, b in tile.convert("RGB").getdata()]
    with open(out, "wb") as f:
        f.write(struct.pack("<%dH" % len(px), *px))
    print(out, im.size)


for n, c in TILES.items():
    make(os.path.join(root, "android/app/src/main/res/drawable-nodpi/logo_%s.png" % n), c, os.path.join(here, n + ".565"))
own = os.path.join(root, "launcher/data/android-res/drawable-nodpi/logo_acorn_own.png")
if os.path.isfile(own):
    os.makedirs(os.path.join(here, "own"), exist_ok=True)
    make(own, TILES["acorn"], os.path.join(here, "own", "acorn.565"))
