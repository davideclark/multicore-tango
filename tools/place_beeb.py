"""Put BEEB.MMB in one piece into the first 4 GB of an SD card that also holds the Amiga files.

  python tools/place_beeb.py <drive letter> <volume label> [--move]      without --move it only shows the plan

MMFS counts 256-byte blocks in 24 bits: beyond 4 GB it reads, and would write, inside other files. The .adf files that are in
the way are moved up the card, then BEEB.MMB (already copied to the card's top folder) into the gap, all with Windows' own
defragmentation call: names and contents stay, and Windows refuses a target that is in use. --move needs administrator
rights; everything is also written to %TEMP%/place_beeb.log. Nothing is ever deleted or overwritten.
"""
import bisect
import ctypes
import os
import struct
import sys
from ctypes import wintypes as w

D, LABEL, MOVE = sys.argv[1][0].upper() + ":\\", sys.argv[2], "--move" in sys.argv
BEEB = D + "BEEB.MMB"
log = open(os.path.join(os.environ["TEMP"], "place_beeb.log"), "w", encoding="utf-8")


def say(m):
    print(m)
    log.write(m + "\n")
    log.flush()


def stop(m):
    say("STOP: " + m)
    sys.exit(1)


k = ctypes.WinDLL("kernel32", use_last_error=True)
BAD = w.HANDLE(-1).value
k.CreateFileW.restype = w.HANDLE
k.CreateFileW.argtypes = [w.LPCWSTR, w.DWORD, w.DWORD, w.LPVOID, w.DWORD, w.DWORD, w.HANDLE]
k.CloseHandle.argtypes = k.FlushFileBuffers.argtypes = [w.HANDLE]
k.DeviceIoControl.argtypes = [w.HANDLE, w.DWORD, w.LPVOID, w.DWORD, w.LPVOID, w.DWORD, ctypes.POINTER(w.DWORD), w.LPVOID]


class MoveData(ctypes.Structure):
    _fields_ = [("h", w.HANDLE), ("vcn", ctypes.c_int64), ("lcn", ctypes.c_int64), ("n", w.DWORD)]


got = w.DWORD()


def handle(path, access=0x80):
    h = k.CreateFileW("\\\\?\\" + path, access, 7, None, 3, 0x02000000, None)
    if h == BAD:
        stop(f"cannot open {path}, error {ctypes.get_last_error()}")
    return h


def extents(path):
    """[(cluster, count)] of a file or folder, in file order."""
    h, r, v = handle(path), [], 0
    while True:
        o, i = ctypes.create_string_buffer(65552), ctypes.c_int64(v)
        ok = k.DeviceIoControl(h, 0x90073, ctypes.byref(i), 8, o, 65552, ctypes.byref(got), None)
        if not ok and ctypes.get_last_error() != 234:
            break
        s = struct.unpack("<q", o.raw[8:16])[0]
        for j in range(struct.unpack("<I", o.raw[:4])[0]):
            a, l = struct.unpack("<qq", o.raw[16 + 16 * j:32 + 16 * j])
            r.append((l, a - s))
            s = a
        if ok:
            break
        v = s
    k.CloseHandle(h)
    return r


lab, fs = ctypes.create_unicode_buffer(64), ctypes.create_unicode_buffer(64)
k.GetVolumeInformationW(D, lab, 64, None, None, None, fs, 64)
if lab.value != LABEL or fs.value != "FAT32":
    stop(f"{D} is '{lab.value}' {fs.value}, not '{LABEL}' FAT32")
spc, bps, a, b = w.DWORD(), w.DWORD(), w.DWORD(), w.DWORD()
k.GetDiskFreeSpaceW(D, ctypes.byref(spc), ctypes.byref(bps), ctypes.byref(a), ctypes.byref(b))
CL = spc.value * bps.value
NEED = -(-os.path.getsize(BEEB) // CL)
LIMIT = (2 ** 32 - 64 * 2 ** 20) // CL - NEED      # 64 MB for the partition's start and the FATs

used = []
for d, _, names in os.walk(D):
    for f in [d] + [os.path.join(d, n) for n in names]:
        used += [(c, n, f) for c, n in extents(f)]
used.sort()
now = extents(BEEB)
say(f"BEEB.MMB: {NEED} clusters of {CL}, now in {len(now)} piece(s) at {now[0][0]}")
if len(now) == 1 and now[0][0] <= LIMIT:
    say("OK: it is in one piece in the first 4 GB")
    sys.exit(0)

at = [u[0] for u in used]
best = None
for s in sorted({u[0] for u in used} | {u[0] + u[1] for u in used}):
    if s > LIMIT:
        break
    i, j = bisect.bisect_left(at, s), bisect.bisect_left(at, s + NEED)
    if i and used[i - 1][0] + used[i - 1][1] > s:
        i -= 1
    names = {u[2] for u in used[i:j]}
    if all(f.lower().endswith(".adf") and not os.path.isdir(f) for f in names) and (best is None or len(names) < len(best[1])):
        best = (s, names)
if best is None:
    stop("no place where only .adf files are in the way")
START, names = best
names = sorted(names)
size = {f: sum(n for _, n in extents(f)) for f in names}
say(f"place: cluster {START}; {len(names)} .adf files to move ({sum(size.values()) * CL / 2**20:.0f} MB)")
with open(os.path.join(os.environ["TEMP"], "place_beeb.files"), "w", encoding="utf-8") as f:
    f.write("\n".join(names))
if not MOVE:
    sys.exit(0)

v = k.CreateFileW("\\\\.\\" + D[:2], 0xC0000000, 3, None, 3, 0, None)
if v == BAD:
    stop("no access to the card: this needs administrator rights")


def move(path, target):
    h, vcn = handle(path), 0
    total = sum(n for _, n in extents(path))
    while vcn < total:
        n = min(512, total - vcn)
        m = MoveData(h, vcn, target + vcn, n)
        if not k.DeviceIoControl(v, 0x90074, ctypes.byref(m), ctypes.sizeof(m), None, 0, ctypes.byref(got), None):
            stop(f"Windows refused to move {path} at {vcn} of {total}, error {ctypes.get_last_error()}")
        vcn += n
    k.CloseHandle(h)
    if extents(path) != [(target, total)]:
        stop(f"{path} is not where it should be")


target = max(c + n for c, n, _ in used) + 64       # free space above everything
for i, f in enumerate(names):
    move(f, target)
    target += size[f]
    if i % 25 == 24:
        say(f"{i + 1} moved")
say(f"all {len(names)} moved")
move(BEEB, START)
k.FlushFileBuffers(v)
say(f"OK: BEEB.MMB in one piece at cluster {START}")
