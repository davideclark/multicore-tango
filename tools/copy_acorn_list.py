"""Copy the first Acorn title list onto an SD card in this PC:  python tools/copy_acorn_list.py <drive letter> <card label> [--write]

From launcher/data/acorn/card (python -m launcher.acorn.make_list). Only the new folder Launcher/acorn is written; it must not be there yet.
version.txt goes last, so a launcher never sees half a list. Then every file is read back from the card itself (past Windows' cache)."""
import ctypes
import hashlib
import mmap
import os
import shutil
import sys
import time
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "launcher", "data", "acorn", "card", "Launcher", "acorn")
BLOCK = 1 << 20
k = ctypes.WinDLL("kernel32", use_last_error=True)
k.CreateFileW.restype = wintypes.HANDLE
k.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
k.ReadFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
k.CloseHandle.argtypes = [wintypes.HANDLE]
buf = mmap.mmap(-1, BLOCK)                                  # page-aligned, as reading without the cache needs
at = ctypes.addressof(ctypes.c_char.from_buffer(buf))


def sha_card(path):
    h = k.CreateFileW(path, 0x80000000, 1, None, 3, 0x20000000, None)       # read; FILE_FLAG_NO_BUFFERING
    if h == wintypes.HANDLE(-1).value:
        raise OSError(ctypes.get_last_error(), path)
    out, n = hashlib.sha256(), wintypes.DWORD()
    try:
        while True:
            if not k.ReadFile(h, at, BLOCK, ctypes.byref(n), None):
                raise OSError(ctypes.get_last_error(), path)
            if not n.value:
                return out.hexdigest()
            out.update(buf[:n.value])
    finally:
        k.CloseHandle(h)


def sha(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def label(root):
    name = ctypes.create_unicode_buffer(64)
    return name.value if k.GetVolumeInformationW(root, name, 64, None, None, None, None, 0) else ""


def main():
    drive, want = sys.argv[1].rstrip(":\\") + ":\\", sys.argv[2]
    if label(drive) != want:
        sys.exit(f"{drive} is {label(drive)!r}, not {want!r}: nothing written")
    for need in ("BEEB.MMB", os.path.join("Launcher", "library", "version.txt")):
        if not os.path.exists(drive + need):
            sys.exit(f"no {need} on it: is this the right card? Nothing written")
    dst = os.path.join(drive, "Launcher", "acorn")
    if os.path.exists(dst):
        sys.exit(f"{dst} is there already: nothing written")
    files = [os.path.relpath(os.path.join(d, n), SRC) for d, _, names in os.walk(SRC) for n in names]
    files.sort(key=lambda f: (f == "version.txt", f))
    size = sum(os.path.getsize(os.path.join(SRC, f)) for f in files)
    free = shutil.disk_usage(drive).free
    print(f"{len(files)} files, {size / 1e6:.0f} MB; free on the card: {free / 1e9:.1f} GB")
    if free < 2 * size + 500e6:
        sys.exit("not enough room")
    if "--write" not in sys.argv:
        return print("nothing written (--write does it)")
    t0 = time.time()
    os.makedirs(os.path.join(dst, "incoming"))
    for i, f in enumerate(files):
        to = os.path.join(dst, f)
        os.makedirs(os.path.dirname(to), exist_ok=True)
        shutil.copyfile(os.path.join(SRC, f), to)
        if i % 1000 == 999:
            print(f"{i + 1} copied ({time.time() - t0:.0f} s)", flush=True)
    print(f"all copied ({time.time() - t0:.0f} s); reading back", flush=True)
    bad = [f for f in files if sha_card(os.path.join(dst, f)) != sha(os.path.join(SRC, f))]
    print(f"{len(files) - len(bad)} of {len(files)} identical ({time.time() - t0:.0f} s)", *bad[:20], sep="\n")
    sys.exit(bool(bad))


if __name__ == "__main__":
    main()
