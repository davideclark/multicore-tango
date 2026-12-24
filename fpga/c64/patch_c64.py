"""Patch a COPY of C64Nano (ab2c993) for the multicore flash chain. Run by build_c64.sh.

  python3 patch_c64.py <copy> <"" or ezflash> --next 0x000000 --roms 0x660000

As in the Amiga (../nanomig/handover.v): the Pico sets value "G" to 0xA5 (only that value; the C64's own "G" is "Pause OSD", 0 or 1) and the
FPGA loads the core at --next; the status reply's fifth byte is 0xB1 = C64 (Amiga 0xB0, Acorns 0xA0-0xAB, rescue core 0xC0).
--roms: flash address of the 1541 drive's DOS ROMs, 128 KB (0x200000 in the original).
--cta861: a standard HDMI signal, 27 MHz pixel clock and 864 clocks a line (50 Hz) instead of 31.5 MHz and 1008, which some screens don't show.
cta861.patch is the part for the HDMI files of joerg-knitter's c64nano_cta861_v2.patch (C64Nano issue #230, 2026-08-29), unchanged; the clocks are
done here. The FPGA has two PLLs, so the drive ROM reader's clock has to come from the new one: 54 MHz (64.125 before; the reader needs
23 clocks = 425 ns of the drive's 508), and the flash chip's clock leaves through an output register, inverted.

--sdram: as in the Acorns (../acorn/patch_sdram.py), whose memory failed for this reason. The chip's clock leaves half a period (7.9 ns) after the
controller's, through a buffer (3.7 ns); the clock takes 2.3 ns to the registers. After a READ command on edge N the data is there from N + 35.8 ns to
N + 48.2 ns (tAC 6, tOH 2.5), and more by the way back; it was taken at N + 49.9, just as it goes. Now all 32 wires are stored half a clock
earlier, at N + 42, and the byte is picked behind the registers at the same moment as before. Write data, its mask and the column address
go out a clock before the command. The pins are in the timing check.

Always: no default values on input ports (":= '1'") of the VHDL files. Gowin 1.9.12.04 (the authors use 1.9.12.03) joins such inputs of an
entity into one net: T65's Rdy, IRQ_n, NMI_n and SO_n all hung on one wrong signal, so the processor never waited for the video chip, got no
interrupts and crashed (seen with --probe and in the netlist, 2026-12-24). All these inputs are connected where they are used, except BCD_en,
which gets its value there. build_c64.sh checks the netlist.

--probe: for tests only: probe.v tells the PC over the Tang's USB what the processor does (probe.py reads it)."""
import argparse, os, re, shutil, subprocess, sys

ap = argparse.ArgumentParser()
ap.add_argument("copy")
ap.add_argument("variant", choices=("", "ezflash"))
ap.add_argument("--next", type=lambda v: int(v, 0), required=True)
ap.add_argument("--cta861", action="store_true")
ap.add_argument("--sdram", action="store_true")
ap.add_argument("--again", type=int, choices=(0, 1), default=0, help="1: the hand-over ends the flash chip's fast read mode twice (more logic)")
ap.add_argument("--hold", type=int, default=40, choices=range(32, 100))   # handover.v; another value is another layout, if a build misses its timing
ap.add_argument("--probe", action="store_true")
ap.add_argument("--dolphin6000", action="store_true")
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
        if s.count(old) == 0 and "\r\n" in s:      # upstream has files of both kinds
            old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
        if s.count(old) != 1:
            sys.exit(f"{name}: found {s.count(old)} times, expected once: {old!r}")
        s = s.replace(old, new)
    open(p, "w", encoding="utf-8", newline="").write(s)


ez = "_" + a.variant if a.variant else ""
subprocess.run([sys.executable, os.path.join(HERE, "patch_flash.py"), os.path.join(SRC, "misc", "flash_dspi.v")], check=True)
shutil.copyfile(os.path.join(HERE, "..", "nanomig", "handover.v"), os.path.join(SRC, "misc", "handover.v"))
patch("misc/sysctrl.v", ("                if(state == 4'd2) data_out <= 8'h00;   // old: core id 2 = C64\n",
                         "                if(state == 4'd2) data_out <= 8'h00;   // old: core id 2 = C64\n"
                         "                if(state == 4'd4) data_out <= 8'hb1;   // multicore-tango: this is the C64\n"))
patch(f"tang/tn20k/c64nano{ez}.vhd",
      ("    ws2812      : out std_logic;\n", "    ws2812      : out std_logic;\n    reconfig_n  : out std_logic; -- multicore-tango\n"),
      ("signal flash_lock      : std_logic;\n", "signal flash_lock      : std_logic;\nsignal flash_off       : std_logic; -- multicore-tango\nsignal leaving         : std_logic;\n"),
      ("    resetn    => flash_lock,\n", "    resetn    => flash_lock and not flash_off,\n    pins_on   => flash_lock,\n"),
      ("    cs        => c1541rom_cs,\n", "    cs        => c1541rom_cs and not leaving,\n"),
      ('(X"2" & "000" & dos_sel & c1541rom_addr)', f'("{a.roms >> 17:07b}" & dos_sel & c1541rom_addr)'),
      ("-- decode SPI/MCU data received for human input devices (HID) \n",
       f"-- multicore-tango: lets the Pico load the next core\nhandover_inst: entity work.handover\ngeneric map (FREE => 11, AGAIN => {a.again}, HOLD => {a.hold})\nport map (\n"
       "  clk        => clk_sys,\n  reset      => not pll_locked_hid,\n  strobe     => mcu_sys_strobe,\n  start      => mcu_start,\n"
       "  data       => mcu_data_out,\n  flash_off  => flash_off,\n  leaving    => leaving,\n  reconfig_n => reconfig_n\n);\n\n"
       "-- decode SPI/MCU data received for human input devices (HID) \n"))
patch("scripts/build_tn20k_ezflash.tcl" if ez else "scripts/build.tcl",
      ("add_file misc/hid.v\n", "add_file misc/hid.v\nadd_file misc/handover.v\n"),
      ("set_option -multi_boot 0\n", f"set_option -multi_boot 1\nset_option -multiboot_spi_flash_address {a.next:08x}\n"))
with open(os.path.join(SRC, "tang/tn20k/c64nano.cst"), "a", newline="") as f:
    f.write('\nIO_LOC "reconfig_n" 9;\nIO_PORT "reconfig_n" IO_TYPE=LVCMOS33;\n')
if a.cta861:
    subprocess.run(["git", "-C", a.copy, "apply", os.path.join(HERE, "cta861.patch")], check=True)
    patch(f"tang/tn20k/c64nano{ez}.vhd",
          ("signal clk_pixel_x5   : std_logic;\n", "signal clk_pixel_x5   : std_logic;\nsignal clk27          : std_logic; -- multicore-tango: HDMI's clocks\n"
           "signal clk27_x5       : std_logic;\nsignal clk27_x10      : std_logic;\nsignal pll27_locked   : std_logic;\n"),
          ("attribute syn_keep of clk_pixel_x5      : signal is 1;\n", "attribute syn_keep of clk27             : signal is 1;\nattribute syn_keep of clk27_x5          : signal is 1;\n"),
          ("component rPLL\n", "component ODDR\n    port (\n        Q0 : out std_logic;\n"
           "        Q1 : out std_logic;\n        D0 : in std_logic;\n        D1 : in std_logic;\n        TX : in std_logic;\n        CLK : in std_logic\n    );\nend component;\n\ncomponent rPLL\n"),
          ("audio_div  <= to_unsigned(342,9) when ntscMode = '1' else to_unsigned(327,9);\n", "audio_div  <= to_unsigned(280,9); -- 27 MHz / 48000 / 2 - 1\n"),
          ("      pll_lock     => pll_locked, \n", "      pll_lock     => pll_locked and pll27_locked,\n"),
          ("      clk_pixel_x5 => clk_pixel_x5,\n", "      clk27        => clk27,\n      clk27_x5     => clk27_x5,\n"),
          ("            CLKOUTD  => clk_pixel_x5,\n", "            CLKOUTD  => open,\n"),
          ("""flashclock: entity work.Gowin_rPLL_flash
    port map (
        clkout  => flash_clk,
        lock    => flash_lock,
        clkoutp => mspi_clk,
        clkoutd => open, -- 32Mhz
        clkin   => clk_in
    );
""", """-- multicore-tango: 27 MHz x 10 = 270 MHz, 135 MHz and 27 MHz for HDMI, 54 MHz for the drive ROM reader
ceaclock: rPLL
        generic map (
            FCLKIN => "27",
            DEVICE => "GW2AR-18C",
            IDIV_SEL => 0,
            FBDIV_SEL => 9,
            ODIV_SEL => 2,
            DYN_SDIV_SEL => 2
        )
        port map (
            CLKOUT   => clk27_x10,
            LOCK     => pll27_locked,
            CLKOUTP  => open,
            CLKOUTD  => clk27_x5,
            CLKOUTD3 => open,
            RESET    => '0',
            RESET_P  => '0',
            CLKIN    => clk_in,
            CLKFB    => '0',
            FBDSEL   => (others => '0'),
            IDSEL    => (others => '0'),
            ODSEL    => (others => '0'),
            PSDA     => (others => '0'),
            DUTYDA   => (others => '0'),
            FDLY     => (others => '1')
        );

div3_inst: CLKDIV
generic map(DIV_MODE => "5", GSREN => "false")
port map(CLKOUT => clk27, HCLKIN => clk27_x5, RESETN => pll27_locked, CALIB => '0');

div4_inst: CLKDIV
generic map(DIV_MODE => "5", GSREN => "false")
port map(CLKOUT => flash_clk, HCLKIN => clk27_x10, RESETN => pll27_locked, CALIB => '0');

flash_lock <= pll27_locked;
mspi_clk_inst: ODDR
port map(Q0 => mspi_clk, Q1 => open, D0 => '0', D1 => '1', TX => '0', CLK => flash_clk);
"""))
    sdc = f"tang/tn20k/c64nano{ez}.sdc"
    s = open(os.path.join(SRC, sdc), encoding="utf-8").read()
    old = [x for x in s.split("\n") if x.startswith("create_generated_clock -name ") and x.split()[2] in ("clk_pixel_x5", "clk_audio", "flash_clk")]
    if len(old) != 3:
        sys.exit(f"{sdc}: not as expected")
    new = [
        "create_generated_clock -name clk27_x10 -source [get_ports {clk_in}] -master_clock clk_in -divide_by 1 -multiply_by 10 [get_pins {ceaclock/CLKOUT}]",
        "create_generated_clock -name clk27_x5 -source [get_ports {clk_in}] -master_clock clk_in -divide_by 1 -multiply_by 5 [get_pins {ceaclock/CLKOUTD}]",
        "create_generated_clock -name clk27 -source [get_pins {ceaclock/CLKOUTD}] -master_clock clk27_x5 -divide_by 5 -multiply_by 1 [get_pins {div3_inst/CLKOUT}]",
        "create_generated_clock -name clk_audio -source [get_pins {div3_inst/CLKOUT}] -master_clock clk27 -divide_by 562 [get_pins {video_inst/clk_audio_s0/Q}]",
        "create_generated_clock -name flash_clk -source [get_pins {ceaclock/CLKOUT}] -master_clock clk27_x10 -divide_by 5 -multiply_by 1 [get_pins {div4_inst/CLKOUT}]"]
    group = "set_clock_groups -asynchronous -group [get_clocks {clk_sys}] -group [get_clocks {flash_clk}]\n"
    patch(sdc, (old[0] + "\n", "\n".join(new) + "\n"), (old[1] + "\n", ""), (old[2] + "\n", ""),
          (group, group + "set_clock_groups -asynchronous -group [get_clocks {clk_sys}] -group [get_clocks {clk27 clk_audio}]\n"))
    patch("scripts/build_tn20k_ezflash.tcl" if ez else "scripts/build.tcl", ("add_file misc/video.v\n", "add_file misc/video.v\nadd_file misc/cea_linebuf.v\n"),
          ("add_file gowin_rpll/gowin_rpll_flash.vhd\n", ""))
if a.sdram:
    patch("sdram8.v",
          ("logic [31:0] sd_data_out;\n", "logic [31:0] sd_data_out;\nlogic [31:0] dq;    // multicore-tango: the wires, half a clock before the byte is needed\nalways_ff @(negedge clk) dq <= sd_data;\n"),
          *((f"dout_q <= sd_data[{b}];", f"dout_q <= dq[{b}];") for b in ("7:0", "15:8", "23:16", "31:24")),
          ("        if(q == STATE_CMD_CONT) begin\n            if(wr) begin\n", "        // multicore-tango: write data, mask and column a clock before the command, and with it\n"
           "        if(q == STATE_CMD_CONT - 3'd1 || q == STATE_CMD_CONT) begin\n            sd_addr <= {3'b100, caddr};\n            if(wr) begin\n"),
          ("            sd_cmd  <= wr ? CMD_WRITE : CMD_READ;\n            sd_addr <= {3'b100, caddr};\n        end\n",
           "        end\n        if(q == STATE_CMD_CONT) sd_cmd  <= wr ? CMD_WRITE : CMD_READ;\n"))
    outs = "O_sdram_addr* O_sdram_ba* O_sdram_dqm* O_sdram_ras_n O_sdram_cas_n O_sdram_wen_n O_sdram_cs_n"
    with open(os.path.join(SRC, f"tang/tn20k/c64nano{ez}.sdc"), "a", newline="") as f:
        f.write(f"""
// multicore-tango: the SDRAM's pins (patch_c64.py --sdram)
set_input_delay -clock {{clk64}} -max 4.1 [get_ports {{IO_sdram_dq*}}]
set_output_delay -clock {{clk64}} -max 3.7 [get_ports {{{outs}}}]
set_output_delay -clock {{clk64}} -max -12.2 [get_ports {{IO_sdram_dq*}}]
// held for two clocks, until 1.9 ns + its own way after the chip has taken it; without a -min the tool takes the -12.2 for the hold check too
set_output_delay -clock {{clk64}} -min 0 [get_ports {{IO_sdram_dq*}}]
report_timing -setup -from [get_ports {{IO_sdram_dq*}}] -max_paths 64 -max_common_paths 1
report_timing -setup -to [get_ports {{IO_sdram_dq* {outs}}}] -max_paths 100 -max_common_paths 1
""")
for name, count in (("t65/T65.vhd", 6), ("c1541/c1541_sd.vhd", 3), ("fpga64_sid_iec.vhd", 8)):
    path = os.path.join(SRC, name)
    text = open(path, encoding="utf-8", newline="").read()
    text, n = re.subn(r"(?m)^([ \t]*\w+[ \t]*:[ \t]*in[ \t]+(?:std_logic|unsigned)\w*[ \t]*(?:\([^)]*\))?)[ \t]*:=[^;]*;", r"\1;", text)
    if n != count:
        sys.exit(f"{name}: {n} default values, expected {count}")
    open(path, "w", encoding="utf-8", newline="").write(text)
patch("cpu_6510.vhd", ("\t\tMode    => \"00\",\n", "\t\tMode    => \"00\",\n\t\tBCD_en  => '1',\n"))
patch("c1541/c1541_logic.vhd", ("      Mode        => \"00\",\n", "      Mode        => \"00\",\n      BCD_en      => '1',\n"))
# DolphinDOS exists with its extra 8 KB of drive memory at 0x8000 (the core's) and at 0x6000 (our ROM file): the same memory answers at both,
# instead of the mirrors of the drive's own memory and ports at 0x6000-0x7FFF. Without it: "29 DISK ID MISMATCH 94 94" on every load.
if a.dolphin6000:
    patch("c1541/c1541_logic.vhd",
          ("    case std_logic_vector'(cpu_a(15)&cpu_a(12)&cpu_a(11)&cpu_a(10)) is\n",
           "    if ext_en = '0' or cpu_a(14 downto 13) /= \"11\" then\n    case std_logic_vector'(cpu_a(15)&cpu_a(12)&cpu_a(11)&cpu_a(10)) is\n"),
          ("      when \"0111\" => uc3_cs2_n <= '0';  -- UC3 (VIA6522) $1C00-$1C0F + mirrors\n      when others => null;\n    end case;\n",
           "      when \"0111\" => uc3_cs2_n <= '0';  -- UC3 (VIA6522) $1C00-$1C0F + mirrors\n      when others => null;\n    end case;\n    end if;\n"),
          ("      when \"100\" => extram_cs <= '1'; -- 8k extra ram \n",
           "      when \"100\" => extram_cs <= '1'; -- 8k extra ram \n      when \"011\" => extram_cs <= ext_en; -- the same at $6000\n"))
if a.probe:
    shutil.copyfile(os.path.join(HERE, "probe.v"), os.path.join(SRC, "misc", "probe.v"))
    patch("fpga64_sid_iec.vhd",
          ("\tramCE       : out std_logic;\n", "\tramCE       : out std_logic;\n\tdbg_en, dbg_we, dbg_irq_n : out std_logic;\n\tdbg_addr : out unsigned(15 downto 0);\n\tdbg_di, dbg_do : out unsigned(7 downto 0);\n"),
          ("cpu: entity work.cpu_6510\n", "dbg_en <= enableCpu and not dma_active; dbg_we <= cpuWe_pre; dbg_irq_n <= irq_cia1 and irq_vic and irq_n and irq_ext_n;\n"
           "dbg_addr <= cpuAddr_pre; dbg_di <= cpuDi; dbg_do <= cpuDo_pre;\n\ncpu: entity work.cpu_6510\n"))
    patch(f"tang/tn20k/c64nano{ez}.vhd",
          ("signal c64_pause      : std_logic;\n", "signal c64_pause      : std_logic;\nsignal dbg_en, dbg_we, dbg_irq_n : std_logic;\nsignal dbg_addr : unsigned(15 downto 0);\nsignal dbg_di, dbg_do : unsigned(7 downto 0);\nsignal dbg_state : std_logic_vector(23 downto 0);\n"),
          ("  ramCE        => ram_ce,\n", "  ramCE        => ram_ce,\n  dbg_en => dbg_en, dbg_we => dbg_we, dbg_irq_n => dbg_irq_n, dbg_addr => dbg_addr, dbg_di => dbg_di, dbg_do => dbg_do,\n"),
          ("  spi_irqn <= spi_intn;\n", """  -- multicore-tango: the pin goes to the PC (USB serial) in this test build
  dbg_state <= pll_locked & flash_lock & pll_locked_hid & ram_ready & system_reset & por & reset_n
             & do_erase & erasing & reset_wait & detach_reset & ioctl_download & loader_busy & c64_pause & flash_ready
             & exrom & game & ntscMode & turbo_mode & boot_easyflash & clear_ram & cart_attached;
  probe_inst: entity work.probe
  port map (clk => clk_in, tx => spi_irqn, clk_sys => clk_sys, reset_n => reset_n, en => dbg_en, we => dbg_we, irq_n => dbg_irq_n,
            addr => std_logic_vector(dbg_addr), din => std_logic_vector(dbg_di), dout => std_logic_vector(dbg_do), mem_ce => ram_ce, vsync => vsync, state => dbg_state);
"""))
    patch("scripts/build_tn20k_ezflash.tcl" if ez else "scripts/build.tcl", ("add_file misc/hid.v\n", "add_file misc/hid.v\nadd_file misc/probe.v\n"))
print("patched", a.copy)
