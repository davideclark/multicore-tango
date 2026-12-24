"""The memory test (acorn_memtest.py) as a disk for the Beeb, Master and Electron:  python tools/make_memtest_disk.py [flash image]

-> fpga/out/memtest.ssd, for the launcher's Add disk. Shift+Break (or *EXEC !BOOT) finds out the machine and starts its test: 200 passes, every
number after PASS must stay 0. The files are the lines the tool would type, read with *EXEC. The ROM checksums come from the flash image:
make the disk again when the ROMs change (not for a new core)."""
import os
import sys

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, ROOT)
from acorn_memtest import program          # noqa: E402
from launcher.acorn import mmb             # noqa: E402

# INKEY-256: 1 = Electron, 253 = Master, 255 (-1) = Beeb
BOOT = ['T$="BEEB":I%=INKEY-256AND255:IFI%=1THENT$="ELK"', 'IFI%=253THENT$="MASTER"', 'OSCLI"EXEC "+T$']
with open(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "fpga", "out", "six-share", "flash.bin"), "rb") as f:
    image = f.read()
files = [("!BOOT", BOOT)] + [(name, program(m, image)) for name, m in (("BEEB", "beeb"), ("MASTER", "master"), ("ELK", "electron"))]
files = [(n, ("\r".join(lines) + "\r").encode("ascii")) for n, lines in files]
assert all(len(x) < 238 for _, d in files for x in d.split(b"\r"))      # BASIC's longest line

disk, cat, sector = bytearray(800 * 256), [], 2
for name, data in files:
    disk[sector * 256:sector * 256 + len(data)] = data
    cat.append((name, len(data), sector))
    sector += (len(data) + 255) // 256
title = b"MEMORY TEST\0"
disk[0:8], disk[256:260] = title[:8], title[8:12]
disk[260], disk[261], disk[262], disk[263] = 1, len(cat) * 8, 3 << 4 | 800 >> 8, 800 & 255      # option 3: *EXEC !BOOT
for i, (name, size, at) in enumerate(reversed(cat), 1):                 # DFS lists the last file first
    disk[i * 8:i * 8 + 8] = name.ljust(7).encode() + b"$"
    disk[256 + i * 8:264 + i * 8] = bytes((0, 0, 0, 0, size & 255, size >> 8, 0, at & 255))
out = os.path.join(ROOT, "fpga", "out", "memtest.ssd")
with open(out, "wb") as f:
    f.write(disk[:sector * 256])
c = mmb.catalogue(bytes(disk))
print(out, sector * 256, "bytes:", c["title"], "option", c.get("opt"), [(x["name"], x["size"]) for x in c["files"]])
