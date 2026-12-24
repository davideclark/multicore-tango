"""Split the flash of a Pico 2 W in BOOTSEL mode into two halves for the firmware (docs/pico-updates.md), once per board. Windows.

  python tools/pico_split.py backup                     the whole flash, read twice, to backups/pico-<serial>-<time>.bin
  python tools/pico_split.py split <firmware.uf2>       backup, then the table and the firmware into half A; settings and pairings stay
  python tools/pico_split.py restore <backup.bin>       the whole flash as it was

For Multicore-1, or with "--serial <serial>" in front for another board (never Acorn-1): exactly that Pico must be in BOOTSEL mode. Backups hold the Bluetooth pairing keys: git-ignored, never publish them.
"""
import os
import struct
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "toolchain", "picotool-2.3.1", "picotool", "picotool.exe")
WORK = os.path.join(ROOT, "firmware", "ab")
SERIAL = "602A305D641C5D8D"
if sys.argv[1:2] == ["--serial"] and len(sys.argv) > 3:
    SERIAL = sys.argv[2].upper()
    del sys.argv[1:3]
    if SERIAL == "98B507D04D7C9155":
        sys.exit("that is Acorn-1")
SIZE, KEEP, HALF_A, HALF = 0x400000, 0x3E2000, 0x2000, 1984 * 1024


def tool(*args):
    r = subprocess.run([TOOL, *args], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"picotool {args[0]}: {(r.stdout + r.stderr).strip()[-600:]}")
    return r.stdout


def right_board():
    ps = "(Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -match '^USB.VID_2E8A' }).InstanceId"
    ids = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True).stdout.split("\n")
    serials = {i.strip().split("\\")[-1] for i in ids if i.strip() and "&MI_" not in i}
    if serials != {SERIAL}:
        sys.exit(f"not (only) the Pico {SERIAL} in BOOTSEL mode: {serials or 'none'}")


def read(name):
    p = os.path.join(WORK, name)
    if os.path.exists(p):
        os.remove(p)
    tool("save", "-a", p)
    with open(p, "rb") as f:
        d = f.read()
    if len(d) != SIZE:
        sys.exit(f"read {len(d)} bytes, not 4 MB")
    return d


def backup():
    a, b = read("read1.bin"), read("read2.bin")
    if a != b:
        sys.exit("two reads differ: nothing written")
    p = os.path.join(ROOT, "backups", f"pico-{SERIAL}-{time.strftime('%Y-%m-%d-%H%M%S')}.bin")
    with open(p, "xb") as f:
        f.write(a)
    print("backup, read twice, identical:", p)
    return a


def write(data, at):
    p = os.path.join(WORK, "part.bin")
    with open(p, "wb") as f:
        f.write(data)
    tool("load", "--ignore-partitions", "-v", p, "-o", hex(0x10000000 + at))


def compare(want):
    got = read("after.bin")
    bad = [hex(i) for i in range(0, SIZE, 4096) if got[i:i + 4096] != want[i:i + 4096]]
    if bad:
        sys.exit(f"DIFFERENT after writing, in {len(bad)} blocks: {bad[:8]}. Don't restart it; restore the backup")
    print("the whole flash is as wanted")


def split(uf2):
    with open(uf2, "rb") as f:
        u = f.read()
    fw = bytearray()
    for i in range(0, len(u), 512):
        at, n = struct.unpack_from("<II", u, i + 12)
        if at != 0x10000000 + len(fw):
            sys.exit("not a firmware in one piece")
        fw += u[i + 32:i + 32 + n]
    if len(fw) > HALF:
        sys.exit("too large for a half")
    p = os.path.join(WORK, "table.bin")
    tool("partition", "create", os.path.join(ROOT, "tools", "pico_partitions.json"), p)
    with open(p, "rb") as f:
        table = f.read().ljust(HALF_A, b"\xff")
    old = backup()
    if old[:len(fw)] != fw:
        print("note: another firmware than this one was on it")
    fw = bytes(fw).ljust((len(fw) + 4095) // 4096 * 4096, b"\xff")
    want = bytearray(old)
    want[:HALF_A], want[HALF_A:HALF_A + len(fw)] = table, fw
    if want[KEEP:] != old[KEEP:]:
        sys.exit("would touch the settings")
    write(fw, HALF_A)
    write(table, 0)
    compare(want)


def main():
    a = sys.argv[1:]
    if not a or (a[0], len(a)) not in (("backup", 1), ("split", 2), ("restore", 2)):
        sys.exit(__doc__)
    os.makedirs(WORK, exist_ok=True)
    right_board()
    if a[0] == "backup":
        backup()
    elif a[0] == "split":
        split(a[1])
    else:
        with open(a[1], "rb") as f:
            d = f.read()
        if len(d) != SIZE:
            sys.exit("not a whole flash")
        write(d, 0)
        compare(d)
    print("done; it is still in BOOTSEL mode: switch it off and on, or picotool reboot")


main()
