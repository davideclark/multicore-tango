"""Patch a COPY of NanoMig (amiga-tango's v0.22 + RTC, 9c75220) for the multicore flash chain. Run by build_amiga.sh.

  python3 patch_nanomig.py <copy> --next 0x100000 [--kick31 0x480000] [--id-byte [0xb2]] [--kick13-once mask]

Hand-over (handover.v): the Pico sets value "G" to 0xA5 (only that value) and the FPGA loads the core at --next. ("M", the Acorns' machine
number, is the stereo mix here.) --id-byte: the status reply's fifth byte becomes 0xB0 = Amiga (0xB1 is the C64, 0xB2 the Amiga 500 core); the Acorns send 0xA0-0xA3 there, the original
NanoMig 0x00.
--kick31: flash address of Kickstart 3.1 (0x400000 in the original). --kick13-once: the 256 KB Kickstart 1.3 is read twice from
0x700000 instead of needing a second copy at 0x740000 (two ways to write it, for the fit)."""
import argparse, os, shutil, sys

ap = argparse.ArgumentParser()
ap.add_argument("copy")
ap.add_argument("--next", type=lambda v: int(v, 0), required=True)
ap.add_argument("--kick31", type=lambda v: int(v, 0))
ap.add_argument("--kick-ones", type=lambda v: int(v, 0), default=0,
                help="bits of the Kickstarts' byte address that are wired to 1 at the flash reader (costs no logic; every Kickstart must have them)")
ap.add_argument("--kick13-once", choices=("mask", "clear"))
ap.add_argument("--id-byte", type=lambda v: int(v, 0), nargs="?", const=0xB0)
# NanoMig's own switches; UART_FIFO_BSRAM and DENISE_BITPLANE_EBR move buffers made of logic into 2 and 8 of the 10 free memory blocks
ap.add_argument("--define", action="append", default=[])
a = ap.parse_args()


def patch(name, *pairs):
    p = os.path.join(a.copy, "src", name)
    s = open(p, encoding="utf-8", newline="").read()
    for old, new in pairs:
        if s.count(old) != 1:
            sys.exit(f"{name}: found {s.count(old)} times, expected once: {old!r}")
        s = s.replace(old, new)
    open(p, "w", encoding="utf-8", newline="").write(s)


shutil.copyfile(os.path.join(os.path.dirname(os.path.abspath(__file__)), "handover.v"), os.path.join(a.copy, "src", "misc", "handover.v"))
if a.id_byte:
    patch("misc/sysctrl.v", ("                if(state == 4'd2) data_out <= 8'h00;   // core id 0 = Generic core\n",
                             "                if(state == 4'd2) data_out <= 8'h00;   // core id 0 = Generic core\n"
                             f"                if(state == 4'd4) data_out <= 8'h{a.id_byte:02x};   // multicore-tango: this is the Amiga\n"))
top = [("    .resetn    ( rst_85m_n   ),\n    .ready     ( flash_ready ),\n", "    .resetn    ( rst_85m_n && !flash_off ),\n    .ready     ( flash_ready ),\n"),
       ("  output							 ws2812,\n", "  output							 ws2812,\n  output							 reconfig_n,	// multicore-tango\n"),
       ("sysctrl #(\n", "wire flash_off;\nhandover handover (.clk(clk_28m), .reset(rst_28m), .strobe(mcu_sys_strobe), .start(mcu_start), .data(mcu_data_out),\n"
                       "                   .flash_off(flash_off), .reconfig_n(reconfig_n));   // multicore-tango\n\nsysctrl #(\n")]
if a.kick31 is not None:
    top.append((" `define DEFAULT_FLASH_ADDR 23'h200000\n", f" `define DEFAULT_FLASH_ADDR 23'h{a.kick31 // 2:06x}\n"))
if a.kick13_once == "mask":
    top.append(("    .address   ( flash_addr  ),\n",
                "    // Kickstart 1.3: the same 256 KB twice\n"
                "    .address   ( {flash_addr[22:18], flash_addr[17] && osd_kickstart != 2'b00, flash_addr[16:0]} ),\n"))
elif a.kick13_once == "clear":
    top.append(("          flash_addr      <= flash_addr + 23'd1;\n",
                "          flash_addr      <= flash_addr + 23'd1;\n"
                "          if(osd_kickstart == 2'b00) flash_addr[17] <= 1'b0;   // Kickstart 1.3: the same 256 KB twice\n"))
if a.kick_ones:
    if a.kick13_once == "mask":
        sys.exit("--kick-ones doesn't go with --kick13-once mask")
    ones = a.kick_ones // 2
    for start in (0x380000, 0x3C0000):                      # Kickstart 1.3 and the third one, in words
        if start & ones != ones:
            sys.exit(f"--kick-ones {a.kick_ones:#x} would move the Kickstart at {start * 2:#x}")
    bits = ", ".join("1'b1" if ones >> b & 1 else f"flash_addr[{b}]" for b in range(22, 17, -1))
    if ones & 0x3FFFF:
        sys.exit("--kick-ones: only bits 19 to 23")
    top.append(("    .address   ( flash_addr  ),\n",
                f"    .address   ( {{{bits}, flash_addr[17:0]}} ),   // multicore-tango: Kickstart 3.1 is at {(a.kick31 // 2 | ones) * 2:#x}\n"))
patch("top.sv", *top)
if a.define:
    patch("scripts/build.tcl", ('	lappend defines "ENABLE_RTC"\n    }\n    set nomidi 0', '	lappend defines "ENABLE_RTC"\n'
          + "".join(f'	lappend defines "{d}"\n' for d in a.define) + '    }\n    set nomidi 0'))
patch("scripts/build.tcl", ("add_file_v misc/sysctrl.v\n", "add_file_v misc/sysctrl.v\nadd_file_v misc/handover.v\n"),
      ("set_option_int -multi_boot 0\n", f"set_option_int -multi_boot 1\nset_option -multiboot_spi_flash_address {a.next:08x}\n"))
with open(os.path.join(a.copy, "src", "tang/nano20k/nanomig_hdmi.cst"), "a", newline="") as f:
    f.write('\nIO_LOC "reconfig_n" 9;\nIO_PORT "reconfig_n" IO_TYPE=LVCMOS33;\n')
print("patched", a.copy)
