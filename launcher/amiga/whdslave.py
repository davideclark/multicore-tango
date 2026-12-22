"""Reading a WHDLoad slave's header (whdload.i, struct WHDLoadSlave), for slave updates.

A .slave is an Amiga hunk executable; the header is at the start of its first code hunk:
  0 ws_Security (moveq #-1,d0 / rts)   4 ws_ID "WHDLOADS"   12 ws_Version   14 ws_Flags
  16 ws_BaseMemSize   20 ws_ExecInstall   24 ws_GameLoader   26 ws_CurrentDir (rptr)   28 ws_DontCache
  30 ws_keydebug   31 ws_keyexit   32 ws_ExpMem (v8)   36 ws_name   38 ws_copy   40 ws_info (rptrs, v10)
An rptr is a 16-bit offset from the start of the header; 0 = none.

  python tools/whdslave.py <file.slave>...
"""
import hashlib
import struct
import sys

HUNK_HEADER, HUNK_CODE = 0x3F3, 0x3E9


def code(b):
    """The first code hunk's bytes."""
    if struct.unpack_from(">I", b, 0)[0] != HUNK_HEADER:
        raise ValueError("not an Amiga executable")
    at = 4
    while struct.unpack_from(">I", b, at)[0]:              # resident library names (none in practice)
        at += 4 + 4 * struct.unpack_from(">I", b, at)[0]
    at += 4
    n, first, last = struct.unpack_from(">III", b, at)
    at += 12 + 4 * (last - first + 1)                       # the hunk size table
    while at < len(b):
        kind = struct.unpack_from(">I", b, at)[0] & 0x3FFFFFFF
        size = struct.unpack_from(">I", b, at + 4)[0] * 4
        if kind == HUNK_CODE:
            return b[at + 8:at + 8 + size]
        raise ValueError("first hunk is not code")
    raise ValueError("no code hunk")


def _str(c, rptr):
    if not rptr or rptr >= len(c):
        return ""
    end = c.index(b"\0", rptr) if b"\0" in c[rptr:] else len(c)
    return c[rptr:end].decode("latin-1")


def info(b):
    """{version, current_dir, keyexit, name, copy, info, sha256} for a slave file's bytes."""
    c = code(b)
    if c[4:12] != b"WHDLOADS":
        raise ValueError("not a WHDLoad slave")
    version, = struct.unpack_from(">H", c, 12)
    current_dir, = struct.unpack_from(">H", c, 26)
    keyexit = c[31]
    out = {"version": version, "current_dir": _str(c, current_dir), "keyexit": keyexit,
           "sha256": hashlib.sha256(b).hexdigest()}
    if version >= 10:
        name, copy, inf = struct.unpack_from(">HHH", c, 36)
        out.update(name=_str(c, name), copy=_str(c, copy), info=_str(c, inf))
    return out


def release(i):
    """The slave's own version line from ws_info ("version 1.3 (2017-12-24)"), "" if it has none."""
    for line in (i.get("info") or "").replace("\r", "\n").replace("\xff", "\n").split("\n"):   # $FF: WHDLoad's line break
        if "version" in line.lower():
            return line.strip()
    return ""


if __name__ == "__main__":
    for p in sys.argv[1:]:
        with open(p, "rb") as f:
            i = info(f.read())
        print(p, {k: v for k, v in i.items() if k != "sha256"}, "|", release(i))
