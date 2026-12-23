"""Build the Pico firmware (pico/FPGA-Companion) with Bluetooth and make a numbered UF2 in firmware/.

  python tools/build_pico.py --board pico2 --name multi1      # Pico 2 W  -> firmware/multicore_PICO2W+multi1.uf2

Copied from acorn-tango on 2026-12-22 (there from amiga-tango) so this repo builds on its own. The toolchain lives in
this repo's git-ignored toolchain/ folder: pico-sdk 2.2.0 and BTstack are fetched there when missing.

Commit the firmware first: the version string comes from `git describe`, and a dirty tree adds "-dirty".

What it works around (all found the hard way on this PC):
* ninja and picotool crash (exit 139 / 0xC0000005) at the very end of every build. On the Pico W the ELF is already there,
  so the crash is ignored once the ELF is newer than the sources.
* On the Pico 2 W (RP2350) the SDK runs `picotool coprodis` in the middle of the build, and the picotool built here (WinLibs GCC 15.2)
  crashes on it for any input. tools/picotool_shim.c is installed in its place: it skips `coprodis` (only a disassembly listing) and
  passes every other command to the real picotool.
* picotool's own UF2 step crashes too, so the UF2 is made by tools/bin2uf2.py (the RP2350 needs `--family rp2350`).
Build directories (git-ignored): pico/FPGA-Companion/src/rp2040/build-ble (Pico W) and build-pico2 (Pico 2 W).
"""
import argparse, glob, os, re, shutil, struct, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
FW = os.path.join(ROOT, "pico", "FPGA-Companion", "src", "rp2040")
SDK = os.path.join(ROOT, "toolchain", "pico-sdk")
# ARM GCC: PICO_TOOLCHAIN_PATH if set, else the PC's install, else (macOS/Linux) the one on PATH
EXE = ".exe" if os.name == "nt" else ""
_gcc = shutil.which("arm-none-eabi-gcc")
TOOLCHAIN = os.environ.get("PICO_TOOLCHAIN_PATH") or (
    r"C:\Program Files (x86)\Arm GNU Toolchain arm-none-eabi\12.2 mpacbti-rel1" if os.name == "nt" or not _gcc
    else os.path.dirname(os.path.dirname(os.path.realpath(_gcc))))
# The Pico 2 W builds use a newer BTstack than the one in Pico SDK 2.2 (lib/btstack 501e6d2b8): with that one a PS4 controller
# (DualShock 4) connected and the controller hung up after 1-2 s; with this one it stays (2026-11-05; the version Bluepad32 carries).
# Fetched into toolchain/btstack when missing. The SDK's CMake still lists src/ble/gatt-service/hids_client.c, which BTstack renamed
# hids_host.c, so a one-line stand-in of the old name includes the new file.
BTSTACK = os.path.join(ROOT, "toolchain", "btstack")
BTSTACK_URL, BTSTACK_COMMIT = "https://github.com/bluekitchen/btstack.git", "8a8b616e04b07612a273978131efad32a083b1ed"
NEW_BTSTACK = "-DPICO_BTSTACK_PATH=" + BTSTACK.replace(os.sep, "/")
BOARDS = {
    "pico":  dict(build="build-ble",   cmake=["-DBOARD=PICO", "-DBLE_LINK=ON"],  tag="PICO",   family=None),
    "pico2": dict(build="build-pico2", cmake=["-DBOARD=PICO2", "-DBLE_LINK=ON", NEW_BTSTACK], tag="PICO2W", family="rp2350"),
    # test build without the BLE link to the screens (they fall back to telnet), e.g. to rule out BLE/classic radio sharing
    "pico2-noble": dict(build="build-pico2-noble", cmake=["-DBOARD=PICO2", "-DBLE_LINK=OFF", NEW_BTSTACK], tag="PICO2W", family="rp2350"),
}


def find_gcc():
    g = shutil.which("gcc")
    if g:
        return g
    hits = glob.glob(os.path.expanduser("~/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs*/mingw64/bin/gcc.exe"))
    if not hits:
        sys.exit("no host gcc found (needed for the picotool stand-in)")
    return hits[0]


def ninja(build, env):
    """Run ninja; its exit code is ignored (it crashes at the end) and the caller looks at the ELF instead."""
    with open(os.path.join(build, "build.log"), "w") as log:
        subprocess.run(["ninja", "fpga_companion.elf"], cwd=build, env=env, stdout=log, stderr=subprocess.STDOUT)


SDK_URL, SDK_TAG = "https://github.com/raspberrypi/pico-sdk.git", "2.2.0"
# The same pins as amiga-tango (docs/mac-build-and-flash.md there): TinyUSB newer than 2.2.0's (mcu_hw.c needs >= 0.20),
# Pico-PIO-USB a plain clone inside it (not a submodule), at the commit tools/patches/pio-usb-rx-bound.patch applies to.
TINYUSB_COMMIT = "c1c673e3e345ed1df04d58310c8545a4a61af9e4"
PIOUSB_URL, PIOUSB_COMMIT = "https://github.com/sekigon-gonnoc/Pico-PIO-USB.git", "b186e36bea0f3bcc2ee94ca1fa81e7f71281443a"


def git_at(repo, commit):
    return subprocess.run(["git", "-C", repo, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip() == commit


def ensure_sdk():
    """toolchain/pico-sdk 2.2.0 + its submodules, TinyUSB and Pico-PIO-USB at the pinned commits; fetched when missing."""
    if not os.path.isdir(os.path.join(SDK, "src")):
        print("fetching pico-sdk", SDK_TAG, "into", SDK)
        subprocess.run(["git", "clone", "-q", "-b", SDK_TAG, SDK_URL, SDK], check=True)
        subprocess.run(["git", "-C", SDK, "submodule", "update", "--init", "-q"], check=True)
    tusb = os.path.join(SDK, "lib", "tinyusb")
    if not git_at(tusb, TINYUSB_COMMIT):
        print("TinyUSB ->", TINYUSB_COMMIT[:7])
        subprocess.run(["git", "-C", tusb, "fetch", "-q", "origin", TINYUSB_COMMIT], check=True)
        subprocess.run(["git", "-C", tusb, "checkout", "-q", TINYUSB_COMMIT], check=True)
    pio = os.path.join(tusb, "hw", "mcu", "raspberry_pi", "Pico-PIO-USB")
    if not os.path.isdir(os.path.join(pio, ".git")):
        print("fetching Pico-PIO-USB", PIOUSB_COMMIT[:7])
        subprocess.run(["git", "clone", "-q", PIOUSB_URL, pio], check=True)
    if not git_at(pio, PIOUSB_COMMIT):
        subprocess.run(["git", "-C", pio, "checkout", "-q", PIOUSB_COMMIT], check=True)


def ensure_btstack():
    """toolchain/btstack at BTSTACK_COMMIT, with the hids_client.c stand-in (see BTSTACK above)."""
    if not os.path.isdir(os.path.join(BTSTACK, "src")):
        print("fetching BTstack", BTSTACK_COMMIT[:7], "into", BTSTACK)
        os.makedirs(BTSTACK, exist_ok=True)
        for cmd in (["git", "init", "-q"], ["git", "remote", "add", "origin", BTSTACK_URL],
                    ["git", "fetch", "-q", "--depth", "1", "origin", BTSTACK_COMMIT], ["git", "checkout", "-q", "FETCH_HEAD"]):
            subprocess.run(cmd, cwd=BTSTACK, check=True)
    head = subprocess.run(["git", "-C", BTSTACK, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    if head != BTSTACK_COMMIT:
        sys.exit(f"toolchain/btstack is at {head[:7]}, expected {BTSTACK_COMMIT[:7]}")
    stub = os.path.join(BTSTACK, "src", "ble", "gatt-service", "hids_client.c")
    if not os.path.exists(stub):
        with open(stub, "w") as f:
            f.write('// stand-in: Pico SDK 2.2 lists the old name, this BTstack renamed it hids_host.c\n#include "hids_host.c"\n')


# Our fixes to the SDK's libraries, applied to toolchain/pico-sdk before every build (it is not in git):
#   pio-usb-rx-bound.patch  Pico-PIO-USB had unbounded waits: a receiver running free on an idle bus, or a send waiting
#                           for a reply that never started, froze
#                           the whole Pico in the 1 ms USB frame interrupt (2026-11-07, docs/pico-usb-freeze-2026-11-07.md)
#   pio-usb-bulk.patch      more than one packet per frame from a USB stick, only while the firmware reads it (mcu_hw.c)
#   pio-usb-retry.patch     3 disturbed packets in a row ended a stick's read for good (it stopped an update, 2026-12-23): more tries
#   tinyusb-msc-lost.patch  a lost transfer is reported at once; before, the reader waited for ever or got the status of the last one
#   btstack-bank-partition.patch  the Bluetooth pairings are read by their real address, also when the firmware runs from a flash partition
PATCHES = [("lib/tinyusb/hw/mcu/raspberry_pi/Pico-PIO-USB", "pio-usb-rx-bound.patch"),
           ("lib/tinyusb/hw/mcu/raspberry_pi/Pico-PIO-USB", "pio-usb-bulk.patch"),
           ("lib/tinyusb/hw/mcu/raspberry_pi/Pico-PIO-USB", "pio-usb-retry.patch"), ("lib/tinyusb", "tinyusb-msc-lost.patch"),
           ("", "btstack-bank-partition.patch")]


def ensure_patches():
    for sub, name in PATCHES:
        repo, patch = os.path.join(SDK, *sub.split("/")), os.path.join(ROOT, "tools", "patches", name)
        if subprocess.run(["git", "-C", repo, "apply", "--reverse", "--check", patch], capture_output=True).returncode == 0:
            continue  # already applied
        r = subprocess.run(["git", "-C", repo, "apply", patch], capture_output=True, text=True)
        if r.returncode:
            sys.exit(f"cannot apply tools/patches/{name} to {sub}: {r.stderr.strip()}")
        print("applied", name)


def install_shim(build):
    d = os.path.join(build, "_deps", "picotool")
    exe, real = os.path.join(d, "picotool.exe"), os.path.join(d, "picotool-real.exe")
    if not os.path.exists(exe):
        return False
    if not os.path.exists(real):
        os.replace(exe, real)
    subprocess.run([find_gcc(), "-O1", "-o", exe, os.path.join(ROOT, "tools", "picotool_shim.c")], check=True)
    print("installed the picotool stand-in in", d)
    return True


def set_version(binf, number):
    """The version in the image's first block (RP2350 data sheet, 5.9: items between two markers), which has no checksum."""
    d = bytearray(open(binf, "rb").read())
    at = d.index(struct.pack("<I", 0xffffded3), 0, 4096) + 4
    while d[at] & 0x7f != 0x7f:                                   # 0xff: the last item
        if d[at] == 0x48:                                         # version: header word, then minor and major
            struct.pack_into("<H", d, at + 4, number)
            open(binf, "wb").write(d)
            return struct.unpack_from("<HH", d, at + 4)[::-1]
        at += 4 * (d[at + 1] if d[at] < 0x80 else struct.unpack_from("<H", d, at + 1)[0])
    sys.exit("no version in the image")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--board", choices=BOARDS, required=True)
    ap.add_argument("--name", required=True, help="suffix for the UF2, e.g. multi1")
    ap.add_argument("--minor", type=int, help="image version 1.<minor> instead of the number of commits, for tests")
    ap.add_argument("--fault", type=int, choices=(1, 2, 3), help="broken on purpose, for tests: 1 hangs at once, 2 crashes, 3 never confirms itself")
    a = ap.parse_args()
    b = BOARDS[a.board]
    ensure_sdk()
    if NEW_BTSTACK in b["cmake"]:
        ensure_btstack()
    ensure_patches()
    build = os.path.join(FW, b["build"])
    env = dict(os.environ, PICO_SDK_PATH=SDK.replace("\\", "/"), PICO_TOOLCHAIN_PATH=TOOLCHAIN)

    dirty = subprocess.run(["git", "-C", os.path.join(ROOT, "pico", "FPGA-Companion"), "status", "--porcelain", "--untracked-files=no", "--", "."],
                           capture_output=True, text=True).stdout.strip()
    if dirty:
        print("WARNING: uncommitted changes in pico/FPGA-Companion, the version string will say -dirty:\n" + dirty)

    os.makedirs(build, exist_ok=True)
    if not os.path.exists(os.path.join(build, "CMakeCache.txt")):
        print("configuring", build)
        subprocess.run(["cmake", "-G", "Ninja", *b["cmake"], "-DCMAKE_BUILD_TYPE=Release", f"-DPICO_SDK_PATH={SDK}",
                        f"-DPICO_TOOLCHAIN_PATH={TOOLCHAIN}", ".."], cwd=build, env=env, check=True, capture_output=True)

    os.utime(os.path.join(FW, "..", "telnetd.c"))            # refreshes the version string (git describe)
    elf = os.path.join(build, "fpga_companion.elf")
    before = os.path.getmtime(elf) if os.path.exists(elf) else 0
    print("building (a few minutes the first time)...")
    ninja(build, env)
    if (not os.path.exists(elf) or os.path.getmtime(elf) <= before) and a.board.startswith("pico2") and install_shim(build):
        print("building again with the stand-in...")
        ninja(build, env)
    if not os.path.exists(elf) or os.path.getmtime(elf) <= before:
        sys.exit(f"no new ELF: see {os.path.join(build, 'build.log')}")

    objcopy = os.path.join(TOOLCHAIN, "bin", "arm-none-eabi-objcopy" + EXE)
    size = os.path.join(TOOLCHAIN, "bin", "arm-none-eabi-size" + EXE)
    binf = os.path.join(build, "fpga_companion.bin")
    subprocess.run([objcopy, "-Obinary", elf, binf], check=True)
    if a.board.startswith("pico2"):
        count = subprocess.run(["git", "-C", ROOT, "rev-list", "--count", "HEAD"], capture_output=True, text=True, check=True).stdout
        print("image version %d.%d" % set_version(binf, a.minor or int(count) + 100))   # + 100: tests on 2026-12-23 used numbers ahead of the count
        if a.fault:
            with open(binf, "rb") as f:
                d = f.read()
            assert d.count(b"PICO-TEST-FAULT:0") == 1
            with open(binf, "wb") as f:
                f.write(d.replace(b"PICO-TEST-FAULT:0", b"PICO-TEST-FAULT:%d" % a.fault))
            print("BROKEN ON PURPOSE:", a.fault)
    out = os.path.join(ROOT, "firmware", f"multicore_{b['tag']}+{a.name}.uf2")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    cmd = [sys.executable, os.path.join(ROOT, "tools", "bin2uf2.py"), binf, out]
    if b["family"]:
        cmd += ["--family", b["family"]]
    subprocess.run(cmd, check=True)

    data = open(out, "rb").read()
    n = len(data) // 512
    ok = all(struct.unpack_from("<II", data, i * 512) == (0x0A324655, 0x9E5D5157) and struct.unpack_from("<I", data, i * 512 + 508)[0] == 0x0AB16F30 for i in range(n))
    fam = hex(struct.unpack_from("<I", data, 28)[0])
    vh = glob.glob(os.path.join(build, "**", "fw_version.h"), recursive=True)
    ver = re.search(r'FW_GIT_VERSION "([^"]*)"', open(vh[0]).read()) if vh else None  # this repo's git describe
    ram = 0
    for line in subprocess.run([size, "-A", elf], capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) >= 3 and p[2].isdigit() and 0x20000000 <= int(p[2]) < 0x20082000:
            ram += int(p[1])
    print(f"\n{out}\n  blocks {n}, valid {ok}, family {fam}\n  version string: {ver.group(1) if ver else '?'}\n  static RAM: {ram} bytes")
    if not ok:
        sys.exit("the UF2 is not valid")


main()
