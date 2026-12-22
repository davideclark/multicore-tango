"""Build fpga/rescue/rescue_probe.v eight ways (minimal; full; without block RAM; without any memory: each plain and compressed) side by side and print the bitstream sizes.

  python fpga/rescue/measure.py [pass]        pass: only the stand-in for flash address 0, which hands over to the Amiga at 0x90000;
                                              needs Gowin 1.9.11.03 (Windows); work files in git-ignored fpga/build-rescue/"""
import json, os, random, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.join(HERE, "..", "build-rescue")
GW = r"C:\Gowin\Gowin_V1.9.11.03_Education_x64\IDE\bin\gw_sh.exe"
PINS = {"sys_clk": 4, "reconfig_n": 9, "btn1_pin": 88, **{f"led[{i}]": 15 + i for i in range(6)}}
FULL = {"companion_ss": 56, "companion_clk": 54, "companion_din": 41, "companion_dout": 42, "companion_intn": 51,
        "flash_cs": 60, "flash_ck": 59, "flash_si": 61, "flash_so": 62}
TMDS = {"tmds_d_p[0]": 35, "tmds_d_p[1]": 37, "tmds_d_p[2]": 39, "tmds_clk_p": 33}


def build(kind, compress, after="00100000"):
    full = kind not in ("minimal", "pass")
    name = kind + ("-compressed" if compress else "-plain")
    d = os.path.join(WORK, name)
    if os.path.exists(d):
        shutil.rmtree(d, onexc=lambda f, path, e: (os.chmod(path, 0o600), f(path)))   # Gowin's .bin is read-only
    os.makedirs(d, exist_ok=True)
    src = open(os.path.join(HERE, "rescue_probe.v")).read()
    open(os.path.join(d, "top.v"), "w").write({"minimal": "`define MINIMAL\n", "pass": "`define MINIMAL\n`define PASS\n", "nobsram": "`define NOBSRAM\n", "regs": "`define REGS\n", "full": ""}[kind] + src)
    random.seed(1)      # random dots: the worst case for compression, a real font does better
    font = "".join(f"{random.randrange(256):02x}\n" for _ in range(1024 if kind == "regs" else 2048))
    for p in ("", "impl/gwsynthesis"):
        os.makedirs(os.path.join(d, p), exist_ok=True)
        open(os.path.join(d, p, "font_probe.hex"), "w").write(font)
    pins = dict(PINS, **(FULL if full else {}))
    cst = "".join(f'IO_LOC "{k}" {v};\nIO_PORT "{k}" IO_TYPE=LVCMOS33;\n' for k, v in pins.items())
    if full:
        cst += "".join(f'IO_LOC "{k}" {v};\nIO_PORT "{k}" PULL_MODE=NONE;\n' for k, v in TMDS.items())
    open(os.path.join(d, "top.cst"), "w").write(cst)
    sdc = "create_clock -name sys_clk -period 37.037 [get_ports {sys_clk}]\n"
    if full:
        sdc += ("create_clock -name companion_clk -period 50 [get_ports {companion_clk}]\n"
                "set_clock_groups -asynchronous -group [get_clocks {companion_clk}] -group [get_clocks {sys_clk}]\n")
    open(os.path.join(d, "top.sdc"), "w").write(sdc)
    opts = {"synthesis_tool": "gowinsynthesis", "output_base_name": "probe", "top_module": "rescue_probe", "verilog_std": "sysv2017",
            "use_mspi_as_gpio": 1, "use_sspi_as_gpio": 1, "bit_format": "bin", "bit_compress": int(compress), "bit_crc_check": 1,
            "multi_boot": 1, "multiboot_spi_flash_address": after, "gen_text_timing_rpt": 1}
    tcl = "set_device GW2AR-LV18QN88C8/I7 -name GW2AR-18C\nadd_file top.v\nadd_file top.cst\nadd_file top.sdc\n"
    tcl += "".join(f"set_option -{k} {v}\n" for k, v in opts.items()) + "run all\n"
    open(os.path.join(d, "build.tcl"), "w").write(tcl)
    r = subprocess.run([GW, "build.tcl"], cwd=d, capture_output=True, text=True, timeout=600)
    open(os.path.join(d, "gowin.log"), "w").write(r.stdout + r.stderr)
    b = os.path.join(d, "impl", "pnr", "probe.bin")
    if not os.path.exists(b):
        return f"{name:20} FAILED\n" + "\n".join(x for x in (r.stdout + r.stderr).splitlines() if "ERROR" in x.upper())[:1500]
    rpt = open(os.path.join(d, "impl", "pnr", "probe.rpt.txt"), errors="replace").read()
    use = [m.group(1).strip() for m in re.finditer(r"^\s*((?:Logic|Register|BSRAM|CLS)\s*\|.*)$", rpt, re.M)]
    size = os.path.getsize(b)
    head = open(b[:-3] + "fs", errors="replace").read(4000)
    really = re.search(r"Compress: (\w+)", head).group(1)    # Gowin ignores the option when the design has block RAM
    return f"{name:20} {size:7} bytes = {size / 1024:6.1f} KB, compression {really}   {'; '.join(re.sub(r'  +', ' ', u) for u in use)}"


if __name__ == "__main__":
    if sys.argv[1:] == ["pass"]:
        sys.exit(print(build("pass", False, "00090000")))
    with ThreadPoolExecutor(8) as ex:
        for line in ex.map(lambda a: build(*a), [(k, c) for k in ("minimal", "full", "nobsram", "regs") for c in (False, True)]):
            print(line, flush=True)
