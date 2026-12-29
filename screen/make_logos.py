"""The first page's logos as RGB565 on their tile's colour. As PlatformIO's pre-build step: puts the three files the firmware embeds
into .pio/logos, with the private Acorn logo where this PC has one (as the Android app). By hand: makes logos/*.565 again."""
import os, shutil, struct, sys

W, H = 140, 57                                          # LOGO_W, LOGO_H in ui.cpp
TILES = {"amiga": (0x00, 0x55, 0xAA), "acorn": (0x1F, 0x8F, 0x50), "c64": (0x6A, 0x45, 0xC0)}


def make(png, colour, out):
    from PIL import Image
    im = Image.open(png).convert("RGBA")
    im.thumbnail((W, H), Image.LANCZOS)
    tile = Image.new("RGBA", (W, H), colour + (255,))
    tile.alpha_composite(im, ((W - im.width) // 2, (H - im.height) // 2))
    px = [(r >> 3) << 11 | (g >> 2) << 5 | b >> 3 for r, g, b in tile.convert("RGB").getdata()]
    with open(out, "wb") as f:
        f.write(struct.pack("<%dH" % len(px), *px))


def main(here, by_hand):
    res = os.path.join(here, "..", "android", "app", "src", "main", "res", "drawable-nodpi")
    own = os.path.join(here, "..", "launcher", "data", "android-res", "drawable-nodpi", "logo_acorn_own.png")
    out = os.path.join(here, "logos" if by_hand else os.path.join(".pio", "logos"))
    os.makedirs(out, exist_ok=True)
    for n, colour in TILES.items():
        to = os.path.join(out, n + ".565")
        if by_hand:
            make(os.path.join(res, "logo_%s.png" % n), colour, to)
            continue
        shutil.copyfile(os.path.join(here, "logos", n + ".565"), to)
        if n == "acorn" and os.path.isfile(own):
            try:
                make(own, colour, to)
            except ImportError:
                print("no Pillow here: the public Acorn logo is used")


try:
    Import("env")                                       # noqa: F821 (PlatformIO)
    main(env["PROJECT_DIR"], False)                     # noqa: F821
except NameError:
    main(os.path.dirname(os.path.abspath(__file__)), True)
