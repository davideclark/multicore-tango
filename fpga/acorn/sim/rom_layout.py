"""Does a packed Acorn ROM area give every core the memory it has today? Runs the cores' own loader in a simulator (WSL, GHDL).

  python3 rom_layout.py <acornroms.bin, the 1 MB of flash 0x500000> [the packed image to write]"""
import concurrent.futures
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
UP = os.path.join(HERE, "../../../../acorn-tango/upstream/TangNano20KMultiboot")
BLOCK = 0x4000
# offset, length, map as in each core's mem_tang_20k.vhd; the blocks a packed area keeps (the others are zeros)
CORES = {"beeb": (0x00000, 0x40000, "FEDCBA9876543210", (4, 7, 8, 14, 15)),
         "master": (0x40000, 0x40000, "FEDCBA9876543210", (4, *range(7, 16))),
         "atom": (0x80000, 0x20000, "0000000076543210", tuple(range(8))),
         "electron": (0xC0000, 0x40000, "FEDCBA9876543210", (0, 1, 2, 3, 4, *range(10, 16)))}


def settings():
    """{core: (offset in the packed area, length, map)}; ../patch_roms.py builds them into the cores."""
    out, at = {}, 0
    for core, (_, _, _, keep) in CORES.items():
        # one less than the length: the loader writes the byte at "length" too, into whatever block the map names
        out[core] = (at, len(keep) * BLOCK - 1, "".join(f"{b:X}" for b in reversed(keep)).rjust(16, "0"))
        at += len(keep) * BLOCK
    return out


def main():
    old = open(sys.argv[1], "rb").read()
    new, packed = b"", settings()
    for core, (at, length, _, keep) in CORES.items():
        for b in set(range(length // BLOCK)) - set(keep):
            assert not any(old[at + b * BLOCK:at + (b + 1) * BLOCK]), f"{core}: block {b} isn't empty"
        assert packed[core][0] == len(new)
        new += b"".join(old[at + b * BLOCK:at + (b + 1) * BLOCK] for b in keep)
    # today the Atom's loader spoils the first byte of its bank 0 (SDDOS) that way: the byte after its 128 KB lands there, so
    # the Atom doesn't see that ROM. Kept: the Atom that was tested is the one without it
    at = packed["atom"][0]
    new = new[:at] + old[0xA0000:0xA0001] + new[at + 1:]
    with tempfile.TemporaryDirectory() as d:
        for name, data in (("old", old), ("new", new)):
            open(f"{d}/{name}.bin", "wb").write(data)
        for kind, src in (("atom", "AtomFpga/gowin/AtomFpga_TangNano20K/src"), ("other", "BeebFpga/src/common/bootstrap")):
            os.mkdir(f"{d}/{kind}")
            subprocess.run(["ghdl", "-a", "--std=08", "-frelaxed", "-fsynopsys", f"--workdir={d}/{kind}", f"{UP}/{src}/spi_flash.vhd",
                            f"{UP}/{src}/bootstrap.vhd", f"{HERE}/rom_copy_tb.vhd"], check=True)

        def run(core, image, at, length, rom_map):
            out, kind = f"{d}/{core}-{image}.out", "atom" if core == "atom" else "other"
            r = subprocess.run(["ghdl", "-r", "--std=08", "-frelaxed", "-fsynopsys", f"--workdir={d}/{kind}", "rom_copy_tb", f"-gIMAGE={d}/{image}.bin",
                                f"-gRESULT={out}", f"-gROM_MAP_HEX={rom_map}", f"-gSTART={at}", f"-gLENGTH={length}",
                                "--ieee-asserts=disable", "--stop-time=2000ms"], capture_output=True, text=True, cwd=d)
            if not os.path.exists(out):
                raise RuntimeError(f"{core} {image}: {r.stdout[-600:]}{r.stderr[-600:]}")
            return open(out, "rb").read()
        with concurrent.futures.ThreadPoolExecutor(8) as pool:
            jobs = {(c, i): pool.submit(run, c, i, *v[c][:3]) for i, v in (("old", CORES), ("new", packed)) for c in CORES}
        for core, (at, length, rom_map, keep) in CORES.items():
            a, b = (jobs[core, i].result()[:0x40000] for i in ("old", "new"))
            want = old[at:at + length].ljust(0x40000, b"\0")
            odd = lambda m: [f"{i:05X}: {want[i]:02X} -> {m[i]:02X}" for i in range(0x40000) if m[i] != want[i]][:4]
            print(f"{core:9}packed at +{packed[core][0]:05X}, {len(keep) * 16} KB, length {packed[core][1]:06X}, map {packed[core][2]}: "
                  f"{'the same memory as today' if a == b else 'DIFFERENT from today'}; not as in the image: today {odd(a)}, packed {odd(b)}")
    print(f"packed: {len(new) // 1024} KB instead of {len(old) // 1024}")
    if len(sys.argv) > 2:
        open(sys.argv[2], "wb").write(new)


if __name__ == "__main__":
    main()
