"""Make the SDRAM wires of an Acorn core safe, in a patched COPY (build_acorn.sh runs it in the project folder):

  python3 patch_sdram.py <core> [place option]
  python3 patch_sdram.py --only <sdramctl.vhd, a copy>       the controller alone (sim/sdram.sh)

1. Writes: data and column address went out with the command itself, 5.2 ns before the chip samples them. They now go out one
   clock earlier, when the wires are idle: 15.6 ns.
2. Reads: the byte was picked out of the 32 wires before the register. Now all 32 are stored first (same clock edge) and the
   byte is picked behind the registers, so the wires are shorter. The byte is there at the same moment as before.
3. Upstream has no timing constraints for the chip's pins, so a build could report 0 violations and still write or read wrong
   bytes (Beeb on Multicore-1, 2026-12-22: letters lost bit 6). The chip's clock leaves half a period (5.2 ns) after the
   controller's, through an output buffer (3.7 ns). The tool counts 2.3 ns for the clock to reach the registers (both clocks).
     read:  data is there 5.2 + 3.7 + 2.3 + tAC 6 after an edge and is taken two edges later -> input delay 17.2 - 10.4 = 6.8
     write: sampled 5.2 + 3.7 + 2.3 after the edge, 1.5 ns setup, 0.3 spare -> output delay 10.4 - 11.2 + 1.8 = 1.0;
            the data has a clock more: 1.0 - 10.4 = -9.4 (a multicycle path to these pins is ignored by Gowin)"""
import pathlib
import re
import sys


def controller(path):
    s = path.read_bytes().decode("latin-1").replace("\r\n", "\n")

    def edit(pattern, new):
        nonlocal s
        s, n = re.subn(pattern, new, s)
        if n != 1:
            sys.exit(f"{path}: found {n} times, not once: {pattern}")
    column = (r"\s*sdram_A_o <= \(others => '0'\);\n\s*sdram_A_o\(COLBITS-1 downto 0\) <= r_A_latched\(B_COL_HI downto B_COL_LO\);\n"
              r"\s*sdram_A_o\(10\) <= '1';[^\n]*\n")
    early = ("if r_cycle(0) = '1' or r_cycle(TIX_RW_CMD) = '1' then   -- multicore-tango: a clock before the command too\n"
             "sdram_A_o <= (others => '0');\nsdram_A_o(COLBITS-1 downto 0) <= r_A_latched(B_COL_HI downto B_COL_LO);\n"
             "sdram_A_o(10) <= '1'; -- auto precharge\n")
    edit(r"when read =>\n(\s*if r_cycle\(TIX_RW_CMD\) = '1' then\n\s*r_cmd <= cmd_read;\n)" + column,
         "when read =>\n" + early + "end if;\n\\1")
    edit(r"when write =>\n(\s*if r_cycle\(TIX_RW_CMD\) = '1' then\n\s*r_cmd <= cmd_write;\n)" + column
         + r"\s*sdram_DQ_io <= DQREP\(r_D_wr_latched\);\n",
         "when write =>\n" + early + "sdram_DQ_io <= DQREP(r_D_wr_latched);\nend if;\n\\1")
    edit(r"ctl_D_rd_o <= DQSLICE\(r_A_latched, sdram_DQ_io\);", "r_DQ <= sdram_DQ_io; r_DQ_A <= r_A_latched;")
    edit(r"\tsignal\s+r_cmd\s*: sdram_cmd;\n", "\\g<0>\tsignal r_DQ : std_logic_vector(sdram_DQ_io'range);   -- multicore-tango: the wires as read\n"
         "\tsignal r_DQ_A : std_logic_vector(ctl_A_i'range);\n")
    edit(r"(\tsignal r_DQ_A [^\n]*\n(?:.*\n)*?begin\n)(?=(?:(?!\tfunction|\tprocedure).*\n)*\Z)", "\\1\tctl_D_rd_o <= r_DQ(31 downto 24) when r_DQ_A(1 downto 0) = \"11\" else r_DQ(23 downto 16) when r_DQ_A(1 downto 0) = \"10\" else\n"
         "\t\tr_DQ(15 downto 8) when r_DQ_A(1 downto 0) = \"01\" else r_DQ(7 downto 0);   -- 32 wires: the Tang Nano 20K\n")
    path.write_bytes(s.encode("latin-1"))


if sys.argv[1] == "--only":
    controller(pathlib.Path(sys.argv[2]))
    sys.exit()
core = sys.argv[1]
controller(pathlib.Path("../src/sdramctl.vhd"))
sdc = pathlib.Path("src/board_timings.sdc")
s = sdc.read_bytes().decode("latin-1")
clk = next((c for c in ("clock_96", "clock_sdram") if re.search(rf"create_generated_clock -name {c}\b", s)), None)
if not clk:
    sys.exit(f"{sdc}: SDRAM clock not found")
outs = "O_sdram_addr* O_sdram_ba* O_sdram_dqm* O_sdram_ras_n O_sdram_cas_n O_sdram_wen_n O_sdram_cs_n"
s = s.replace("e_mem/sdram_ctl/ctl_D_rd*", "e_mem/sdram_ctl/r_DQ*")      # the Atom's: the read registers are ours now
sdc.write_bytes((s + f"""
// multicore-tango: the SDRAM's pins (patch_sdram.py)
set_input_delay -clock {clk} -max 6.8 [get_ports {{IO_sdram_dq*}}]
set_output_delay -clock {clk} -max 1.0 [get_ports {{{outs}}}]
set_output_delay -clock {clk} -max -9.4 [get_ports {{IO_sdram_dq*}}]
report_timing -setup -from [get_ports {{IO_sdram_dq*}}] -max_paths 64 -max_common_paths 1
report_timing -setup -to [get_ports {{IO_sdram_dq* {outs}}}] -max_paths 100 -max_common_paths 1
""").encode("latin-1"))
if len(sys.argv) > 2:
    p = pathlib.Path("impl/tang20k_process_config.json")
    t, n = re.subn(r'("Place_Option"\s*:\s*)"\d"', rf'\1"{int(sys.argv[2])}"', p.read_text())
    if n != 1:
        sys.exit("Place_Option not found")
    p.write_text(t)
print(f"SDRAM: data and column a clock earlier, pins constrained to {clk}, place option {sys.argv[2] if len(sys.argv) > 2 else 'unchanged'}")
