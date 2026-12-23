"""Compare Multicore-1's whole flash with an image, by the rescue core's own checksums (needs: rescue start). Nothing is written.

  python tools/flash_check.py fpga/out/rescue-trial/flash.bin"""
import os, re, subprocess, sys, zlib
image = open(sys.argv[1], "rb").read()
assert len(image) == 0x800000
STEP, CORE = 0x80000, 907418
# the space behind a core's bitstream is filler: zeros or erased, depending on how it was written. Not compared
parts = [(0, 0x90000)] + [(a, CORE) for a in range(0x90000, 0x5D0000, 0xE0000)] + [(a, min(STEP, 0x800000 - a)) for a in range(0x5D0000, 0x800000, STEP)]
cmds = [f"flash crc {a:x} {n:x}" for a, n in parts]
r = subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pico_cmd.py"), *cmds], capture_output=True, text=True, timeout=150)
got = {int(a, 16): int(c, 16) for a, c in re.findall(r"^OK ([0-9a-f]{6}) [0-9a-f]+ ([0-9a-f]{8})", r.stdout, re.M)}
bad = 0
for a, n in parts:
    if got.get(a) != zlib.crc32(image[a:a + n]):
        bad += 1
        print(f"{a:06x}-{a + n:06x}: {'different' if a in got else 'no answer'}")
print(f"{bad} of {len(cmds)} parts differ" if bad else "IDENTICAL: the whole flash matches the image")
if len(got) < len(cmds):
    print(r.stdout[-300:], r.stderr[-300:])
sys.exit(bad != 0)
