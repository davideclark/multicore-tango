"""Patch a COPY of C64Nano (ab2c993) for the multicore flash chain. Run by build_c64.sh.

  python3 patch_c64.py <copy> <"" or ezflash> --next 0x000000 --roms 0x660000

As in the Amiga (../nanomig/handover.v): the Pico sets value "G" to 0xA5 (only that value; the C64's own "G" is "Pause OSD", 0 or 1) and the
FPGA loads the core at --next; the status reply's fifth byte is 0xB1 = C64 (Amiga 0xB0, Acorns 0xA0-0xAB, rescue core 0xC0).
--roms: flash address of the 1541 drive's DOS ROMs, 128 KB (0x200000 in the original)."""
import argparse, os, shutil, sys

ap = argparse.ArgumentParser()
ap.add_argument("copy")
ap.add_argument("variant", choices=("", "ezflash"))
ap.add_argument("--next", type=lambda v: int(v, 0), required=True)
ap.add_argument("--roms", type=lambda v: int(v, 0), required=True)
a = ap.parse_args()
if a.roms & 0x1FFFF or not 0 <= a.roms < 0x800000:
    sys.exit("--roms: a multiple of 0x20000 inside the 8 MB")
if a.next & 0xFFFF or not 0 <= a.next < 0x800000:
    sys.exit("--next: a multiple of 0x10000 inside the 8 MB")
HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(a.copy, "src")


def patch(name, *pairs):
    p = os.path.join(SRC, name)
    s = open(p, encoding="utf-8", newline="").read()
    for old, new in pairs:
        if s.count(old) != 1:
            sys.exit(f"{name}: found {s.count(old)} times, expected once: {old!r}")
        s = s.replace(old, new)
    open(p, "w", encoding="utf-8", newline="").write(s)


ez = "_" + a.variant if a.variant else ""
shutil.copyfile(os.path.join(HERE, "..", "nanomig", "handover.v"), os.path.join(SRC, "misc", "handover.v"))
patch("misc/sysctrl.v", ("                if(state == 4'd2) data_out <= 8'h00;   // old: core id 2 = C64\n",
                         "                if(state == 4'd2) data_out <= 8'h00;   // old: core id 2 = C64\n"
                         "                if(state == 4'd4) data_out <= 8'hb1;   // multicore-tango: this is the C64\n"))
patch(f"tang/tn20k/c64nano{ez}.vhd",
      ("    ws2812      : out std_logic;\n", "    ws2812      : out std_logic;\n    reconfig_n  : out std_logic; -- multicore-tango\n"),
      ("signal flash_lock      : std_logic;\n", "signal flash_lock      : std_logic;\nsignal flash_off       : std_logic; -- multicore-tango\n"),
      ("    resetn    => flash_lock,\n", "    resetn    => flash_lock and not flash_off,\n"),
      ('(X"2" & "000" & dos_sel & c1541rom_addr)', f'("{a.roms >> 17:07b}" & dos_sel & c1541rom_addr)'),
      ("-- decode SPI/MCU data received for human input devices (HID) \n",
       "-- multicore-tango: lets the Pico load the next core\nhandover_inst: entity work.handover\ngeneric map (FREE => 11)\nport map (\n"
       "  clk        => clk_sys,\n  reset      => not pll_locked_hid,\n  strobe     => mcu_sys_strobe,\n  start      => mcu_start,\n"
       "  data       => mcu_data_out,\n  flash_off  => flash_off,\n  reconfig_n => reconfig_n\n);\n\n"
       "-- decode SPI/MCU data received for human input devices (HID) \n"))
patch("scripts/build_tn20k_ezflash.tcl" if ez else "scripts/build.tcl",
      ("add_file misc/hid.v\n", "add_file misc/hid.v\nadd_file misc/handover.v\n"),
      ("set_option -multi_boot 0\n", f"set_option -multi_boot 1\nset_option -multiboot_spi_flash_address {a.next:08x}\n"))
with open(os.path.join(SRC, "tang/tn20k/c64nano.cst"), "a", newline="") as f:
    f.write('\nIO_LOC "reconfig_n" 9;\nIO_PORT "reconfig_n" IO_TYPE=LVCMOS33;\n')
print("patched", a.copy)
