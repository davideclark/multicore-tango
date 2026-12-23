"""Build the rescue core: fpga/rescue/rescue.v -> fpga/out/rescue.bin (Gowin 1.9.11.03 on Windows, about a minute).

  python fpga/rescue/build.py
  python fpga/rescue/build.py --font       only write the font (for the simulation)
The bitstream must stay within 0x90000 bytes, which it does only without block RAM. Work files: git-ignored fpga/build-rescue/."""
import os, re, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
from measure import FULL, GW, PINS, TMDS

SIZE = 0x90000


def font():
    """Victoria Medium 8x8 out of the Pico firmware's u8g2 (columns, lowest bit at the top) as rows, highest bit left; codes 0-31 blank"""
    s = open(os.path.join(ROOT, "pico/FPGA-Companion/src/u8g2/csrc/u8x8_fonts.c"), encoding="latin-1").read()
    s = s[s.index("u8x8_font_victoriamedium8_r[772]"):]
    s = s[s.index("=") + 1:s.index(";\n")]
    raw = bytearray()
    for part in re.findall(r'"((?:[^"\\]|\\.)*)"', s):
        for m in re.finditer(r"\\([0-7]{1,3})|\\(.)|(.)", part):
            raw.append(int(m[1], 8) if m[1] else ord({"n": "\n", "r": "\r", "t": "\t"}.get(m[2], m[2])) if m[2] else ord(m[3]))
    first, last, w, h = raw[:4]
    assert (first, last, w, h) == (32, 127, 1, 1) and len(raw) >= 4 + 95 * 8, (raw[:4], len(raw))
    out = bytearray(1024)
    for c in range(first, 127):
        col = raw[4 + (c - 32) * 8:][:8]
        for y in range(8):
            out[c * 8 + y] = sum((col[x] >> y & 1) << (7 - x) for x in range(8))
    return "".join(f"{b:02x}\n" for b in out)


def build(name, next_core="00090000"):
    d = os.path.join(ROOT, "fpga", "build-rescue", name)
    os.makedirs(os.path.join(d, "impl", "gwsynthesis"), exist_ok=True)
    result = os.path.join(d, "impl", "pnr", "rescue.bin")
    if os.path.exists(result):
        os.chmod(result, 0o600)
        os.remove(result)
    for f in ("rescue.v", "tmds.v"):
        s = open(os.path.join(HERE, f)).read()
        open(os.path.join(d, f), "w").write(s)
    for p in ("", "impl/gwsynthesis"):
        open(os.path.join(d, p, "font8x8.hex"), "w").write(font())
        open(os.path.join(d, p, "blank.hex"), "w").write("20\n" * 2048)
    cst = "".join(f'IO_LOC "{k}" {v};\nIO_PORT "{k}" IO_TYPE=LVCMOS33;\n' for k, v in {**PINS, **FULL}.items() if k != "btn1_pin")
    cst += "".join(f'IO_LOC "{k}" {v};\nIO_PORT "{k}" PULL_MODE=NONE;\n' for k, v in TMDS.items())
    open(os.path.join(d, "top.cst"), "w").write(cst)
    open(os.path.join(d, "top.sdc"), "w").write(
        "create_clock -name sys_clk -period 37.037 [get_ports {sys_clk}]\n"
        "create_clock -name companion_clk -period 50 [get_ports {companion_clk}]\n"
        "set_clock_groups -asynchronous -group [get_clocks {companion_clk}] -group [get_clocks {sys_clk}]\n")
    opts = {"synthesis_tool": "gowinsynthesis", "output_base_name": "rescue", "top_module": "rescue", "verilog_std": "sysv2017",
            "use_mspi_as_gpio": 1, "use_sspi_as_gpio": 1, "bit_format": "bin", "bit_compress": 0, "bit_crc_check": 1,
            "multi_boot": 1, "multiboot_spi_flash_address": next_core, "gen_text_timing_rpt": 1}
    open(os.path.join(d, "build.tcl"), "w").write(
        "set_device GW2AR-LV18QN88C8/I7 -name GW2AR-18C\nadd_file rescue.v\nadd_file tmds.v\nadd_file top.cst\nadd_file top.sdc\n"
        + "".join(f"set_option -{k} {v}\n" for k, v in opts.items()) + "run all\n")
    r = subprocess.run([GW, "build.tcl"], cwd=d, capture_output=True, text=True, timeout=900)
    log = r.stdout + r.stderr
    open(os.path.join(d, "gowin.log"), "w").write(log)
    if not os.path.exists(result):
        sys.exit("FAILED\n" + "\n".join(x for x in log.splitlines() if "ERROR" in x)[:3000])
    data = open(result, "rb").read()
    rpt = open(os.path.join(d, "impl", "pnr", "rescue.rpt.txt"), errors="replace").read()
    for m in re.finditer(r"^\s*((?:Logic|Register|BSRAM|CLS)\s*\|.*)$", rpt, re.M):
        print("  ", re.sub(r"  +", " ", m.group(1)))
    timing = open(os.path.join(d, "impl", "pnr", "rescue.tr"), errors="replace").read()
    bad = re.findall(r"Numbers? of .*(?:Setup|Hold|Endpoints).*|.*Violated.*:.*\d.*", timing)
    print("  ", "; ".join(re.sub(r"\s+", " ", x) for x in bad))
    warn = sorted({x.strip()[:170] for x in log.splitlines() if "WARN" in x})
    print("   warnings:", len(warn), *warn[:12], sep="\n   ")
    if len(data) > SIZE:
        sys.exit(f"{name}: {len(data)} bytes, more than {SIZE}: block RAM in it?")
    out = os.path.join(ROOT, "fpga", "out", name + ".bin")
    shutil.copyfile(result, out)
    print(name, len(data), "bytes ->", out)


if __name__ == "__main__":
    if "--font" in sys.argv:
        os.makedirs(os.path.join(ROOT, "fpga", "build-rescue"), exist_ok=True)
        open(os.path.join(ROOT, "fpga", "build-rescue", "font8x8.hex"), "w").write(font())
        open(os.path.join(ROOT, "fpga", "build-rescue", "blank.hex"), "w").write("20\n" * 2048)
    else:
        build("rescue")
