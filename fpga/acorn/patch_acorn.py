"""Patch a COPY of acorn-tango's fpga folder so that its cores drive the SD card in SD mode (see sd_host.vhd).

  python3 patch_acorn.py <copy of fpga> <core>

acorn-tango itself is never changed: build_acorn.sh makes the copy. Every replacement must fit exactly once."""
import pathlib
import re
import shutil
import sys

fpga, core = pathlib.Path(sys.argv[1]), sys.argv[2]
here = pathlib.Path(__file__).resolve().parent
SPI_CLK = {"atom": "clock_main", "electron": "clock_48", "beeb": "clock_48", "master": "clock_48"}[core]   # drives the core's SPI port


def edit(name, reps):
    p = fpga / name
    s = p.read_text(encoding="utf-8")
    for a, b in reps:
        if s.count(a) != 1:
            sys.exit(f"{name}: found {s.count(a)} times, not once: {a}")
        s = s.replace(a, b)
    p.write_text(s, encoding="utf-8", newline="\n")


for f in ("acorn_sdc.vhd", "sd_host.vhd", "spi_card_port.vhd"):
    shutil.copy(here / f, fpga / "common" / f)

edit("common/acorn_tango_bridge.vhd", [
    ("        tf_cs          : out std_logic;\n        tf_sclk        : out std_logic;\n"
     "        tf_mosi        : out std_logic;\n        tf_miso        : in  std_logic;\n",
     "        tf_cs          : out std_logic;      -- DAT3: let go, the pull-up keeps the card out of SPI mode\n"
     "        tf_sclk        : out std_logic;\n        tf_mosi        : inout std_logic;    -- CMD\n"
     "        tf_miso        : inout std_logic;    -- DAT0\n        core_spi_clk   : in  std_logic;\n"
     "        core_tf_miso   : out std_logic;\n"),
    ("    signal sdc_own       : std_logic;\n    signal sdc_cs, sdc_sclk, sdc_mosi : std_logic;\n",
     "    signal cmd_o, cmd_oe, dat_o, dat_oe : std_logic;\n"),
    ("            card_own       => sdc_own,\n            sd_cs          => sdc_cs,\n            sd_sclk        => sdc_sclk,\n"
     "            sd_mosi        => sdc_mosi,\n            sd_miso        => tf_miso\n",
     "            core_clk       => core_spi_clk,\n            core_cs        => core_tf_cs,\n"
     "            core_sclk      => core_tf_sclk,\n            core_mosi      => core_tf_mosi,\n"
     "            core_miso      => core_tf_miso,\n            sd_clk         => tf_sclk,\n"
     "            cmd_o          => cmd_o,\n            cmd_oe         => cmd_oe,\n            cmd_i          => tf_mosi,\n"
     "            dat_o          => dat_o,\n            dat_oe         => dat_oe,\n            dat_i          => tf_miso\n"),
    ("    tf_cs   <= sdc_cs   when sdc_own = '1' else core_tf_cs;\n"
     "    tf_sclk <= sdc_sclk when sdc_own = '1' else core_tf_sclk;\n"
     "    tf_mosi <= sdc_mosi when sdc_own = '1' else core_tf_mosi;\n",
     "    tf_cs   <= 'Z';\n    tf_mosi <= cmd_o when cmd_oe = '1' else 'Z';\n    tf_miso <= dat_o when dat_oe = '1' else 'Z';\n"),
])

edit("patch_top.py", [
    ("            core_tf_mosi   => acorn_core_tf_mosi,\n",
     "            core_tf_mosi   => acorn_core_tf_mosi,\n            core_tf_miso   => acorn_core_tf_miso,\n"
     f"            core_spi_clk   => {SPI_CLK},\n"),
    ('    for p in ("tf_cs", "tf_sclk", "tf_mosi"):\n',
     '    for p in ("tf_mosi", "tf_miso"):       # CMD and DAT0 go both ways\n'
     '        ports, n = re.subn(rf"(\\n\\s*{p}\\s*:\\s*)(?:in|out)\\b", r"\\1inout", ports)\n'
     '        if n != 1:\n            sys.exit(f"{p} port not found")\n'
     '    for p in ("tf_cs", "tf_sclk", "tf_mosi", "tf_miso"):\n'),
])

cst = f"{core}/acorn_tango_{core}.cst"
edit(cst, [(f'IO_PORT "{p}" IO_TYPE=LVCMOS33;', f'IO_PORT "{p}" IO_TYPE=LVCMOS33 PULL_MODE=UP;')
           for p in ("tf_cs", "tf_mosi", "tf_miso")])
