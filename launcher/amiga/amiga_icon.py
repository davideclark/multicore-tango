"""Read the default tool and tooltypes of an Amiga .info icon (OS 1.x-3.1
DiskObject; NewIcons/ColorIcons data lives in tooltypes or after them and is
ignored here)."""
import struct


def _image(b, o):
    w, h, depth = struct.unpack_from(">HHH", b, o + 4)
    has_data = struct.unpack_from(">I", b, o + 10)[0]
    return o + 20 + (((w + 15) // 16) * 2 * h * depth if has_data else 0)


def _string(b, o):
    n = struct.unpack_from(">I", b, o)[0]
    return b[o + 4:o + 4 + n].split(b"\0")[0].decode("latin-1"), o + 4 + n


def read(b):
    """(default_tool, [tooltypes]) or None if it is not an icon."""
    if len(b) < 78 or b[:2] != b"\xe3\x10":
        return None
    gadget_render, select_render = struct.unpack_from(">II", b, 4 + 18)
    default_tool, tooltypes = struct.unpack_from(">II", b, 50)
    drawer = struct.unpack_from(">I", b, 66)[0]
    o = 78
    if drawer:
        o += 56
    if gadget_render:
        o = _image(b, o)
    if select_render:
        o = _image(b, o)
    tool = None
    if default_tool:
        tool, o = _string(b, o)
    tts = []
    if tooltypes:
        count = struct.unpack_from(">I", b, o)[0] // 4 - 1
        o += 4
        for _ in range(count):
            s, o = _string(b, o)
            tts.append(s)
    return tool, tts


def whdload_args(tooltypes):
    """Tooltypes as WHDLoad command line arguments: comments, disabled
    "(...)" entries, NewIcon image data and WHDLoad's own bookkeeping out."""
    out = []
    for t in tooltypes:
        t = t.strip()
        if not t or t[0] in "(;*" or t.startswith(("IM1=", "IM2=")) or "DON'T EDIT" in t:
            continue
        key = t.split("=", 1)[0].upper()
        if key in ("SLAVE", "PRELOADSIZE", "CONFIG"):
            continue
        out.append(t if "=" not in t or " " not in t else '{}="{}"'.format(*t.split("=", 1)))
    return out


# ---------------------------------------------------------------- the icon's picture (2026-12-12)
# Used for a title's cover when no box art or screenshot can be found (WHDLoad packs carry the game's NewIcon).

def _newicon_bits(line, rle_bits=7):
    """One NewIcon tooltype line as bits: chars 0x20-0x6F and 0xA1-0xD0 carry 7 bits each, 0xD1-0xFF are runs of
    (c - 0xD0) * 7 zero bits. Each line is decoded on its own: bits left over at its end are dropped."""
    out = []
    for ch in line.encode("latin-1"):
        if 0x20 <= ch <= 0x6F:
            v = ch - 0x20
        elif 0xA1 <= ch <= 0xD0:
            v = ch - 0x51
        elif ch >= 0xD1:
            out.extend([0] * ((ch - 0xD0) * rle_bits))
            continue
        else:
            continue
        out.extend((v >> (6 - i)) & 1 for i in range(7))
    return out


def _value(bits, pos, n):
    v = 0
    for i in range(n):
        v = (v << 1) | bits[pos + i]
    return v


def newicon(tooltypes, which="IM1="):
    """The NewIcon picture in the tooltypes as (width, height, [(r, g, b) or None for transparent]), or None."""
    lines = [t[4:] for t in tooltypes if t.startswith(which)]
    if not lines or len(lines[0]) < 5:
        return None
    h = lines[0]
    transparent = h[0] == "B"
    w, hh = ord(h[1]) - 0x21, ord(h[2]) - 0x21
    ncol = ((ord(h[3]) - 0x21) << 6) + (ord(h[4]) - 0x21)
    depth = max(1, (ncol - 1).bit_length())
    pal, data, used = [], [], 0
    while len(pal) < ncol and used < len(lines):          # the palette: 3 bytes a colour, whole bytes per line
        b = _newicon_bits(lines[used][5:] if used == 0 else lines[used])
        used += 1
        data += [_value(b, i * 8, 8) for i in range(len(b) // 8)]
        while len(data) >= 3 and len(pal) < ncol:
            pal.append(tuple(data[:3]))
            data = data[3:]
    px = []
    for line in lines[used:]:                              # the pixels: depth bits each, whole pixels per line
        b = _newicon_bits(line)
        px += [_value(b, i * depth, depth) for i in range(len(b) // depth)]
    out = [None if (transparent and c == 0) or c >= len(pal) else pal[c] for c in px[:w * hh]]
    out += [None] * (w * hh - len(out))
    return w, hh, out


# MagicWB's 8 colours then the rest of a common 16-colour Workbench palette, for old planar icons
_WB = [(149, 149, 149), (0, 0, 0), (255, 255, 255), (59, 103, 162), (123, 123, 123), (175, 175, 175), (170, 144, 124),
       (255, 169, 151), (0, 0, 255), (50, 50, 50), (96, 128, 96), (226, 209, 119), (255, 212, 203), (122, 96, 72),
       (210, 210, 210), (229, 93, 93)]


def planar(b):
    """The icon's own (OS 1.x-3.1) image as (width, height, [(r, g, b)]) with a Workbench palette, or None."""
    if len(b) < 98 or b[:2] != b"\xe3\x10" or not struct.unpack_from(">I", b, 4 + 18)[0]:
        return None
    o = 78 + (56 if struct.unpack_from(">I", b, 66)[0] else 0)
    w, h, depth = struct.unpack_from(">HHH", b, o + 4)
    o += 20
    row = ((w + 15) // 16) * 2
    out = []
    for y in range(h):
        for x in range(w):
            v = 0
            for p in range(depth):
                if b[o + p * row * h + y * row + x // 8] & (0x80 >> (x % 8)):
                    v |= 1 << p
            out.append(_WB[v % 16])
    return w, h, out


def picture(b):
    """The icon's best picture (the NewIcon if it has one, else its own image) as (w, h, pixels), or None."""
    r = read(b)
    return (newicon(r[1]) if r else None) or planar(b)
