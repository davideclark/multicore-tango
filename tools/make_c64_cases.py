"""What the web launcher's C64 code says, for the Android app's test (C64Test):  python tools/make_c64_cases.py"""
import json
import os
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, ROOT)
from launcher.c64 import addgame, gamepics      # noqa: E402
from launcher.c64.keys import KEYS, RUN, SHIFT  # noqa: E402
import hashlib                                  # noqa: E402

names = ["ouch_run_v1.2", "Vice and Velocity", "sub-hunter-c64 (1)", "honey bee!", "it's 2nd game", "___", "A.B.C.", "x" * 70, "iceblox_plus-1.0.3", "Caf\u00e9 [cr]", "v1.2", "game 1.0"]
keys = ["Honey Bee", "Ouch! Run", "a%b/c:d\\e", "Caf\u00e9", "It's (2), +1 & 3.0_x-y"]


def crt(kind, chip=b"CHIP"):
    return b"C64 CARTRIDGE   " + bytes([0, 0, 0, 0x40, 1, 0]) + kind.to_bytes(2, "big") + bytes(40) + chip + bytes(80)


typing = []
for c in RUN + "\n":
    usage, shift = KEYS[c]
    typing += [f"key {SHIFT:02x} down"] * shift + [f"key {usage:02x} down", f"key {usage:02x} up"] + [f"key {SHIFT:02x} up"] * shift
files = [(crt(0), "crt"), (crt(32), "crt"), (crt(77), "crt"), (crt(0, b"CHAP"), "crt"), (b"x" * 99, "crt"), (b"", "crt"), (b"x" * 99, "d64"), (b"GCR-1541", "g64"), (b"GCR", "g64"), (b"ab", "prg"), (b"abc", "prg")]
out = {"titles": [[n, addgame.title(n)] for n in names], "keys": [[k, gamepics.key(k)] for k in keys],
       "picture": f"{gamepics.key('Ouch! Run')}.{hashlib.sha1(bytes([1, 2, 3])).hexdigest()[:8]}.webp",
       "typing": typing + ["key release"], "wrong": [[d.hex(), e, addgame.wrong(e, d)] for d, e in files]}
with open(os.path.join(ROOT, "android/app/src/test/resources/c64_cases.json"), "w", encoding="utf-8") as f:
    json.dump(out, f, indent=0)
