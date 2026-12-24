"""In a copy of C64Nano's misc/flash_dspi.v: the reader's pins are let go by an input of their own (pins_on), no longer by its reset:
  python patch_flash.py <flash_dspi.v>
So the hand-over's resets drive the flash chip's select line high instead of leaving it to float (docs/c64.md). And the first step after the reset waits for one register (awake): the reset comes from another clock, and when the reader's registers left it one
clock apart, the 16 ones that end the chip's continuous read mode went out with the chip not selected. (Resetting the whole reader through a synchroniser
does it too, but 0 of 16 layouts met the memory timing.) Used by patch_c64.py and run_tests.sh."""
import sys

p = sys.argv[1]
s = open(p, encoding="utf-8", newline="").read()
for old, new, count in ((" input\t\t   resetn,", " input\t\t   resetn,\n input\t\t   pins_on,", 1), ("!resetn?1'bz", "!pins_on?1'bz", 5),
                        ("reg\t\t   dspi_mode;", "reg\t\t   dspi_mode;\nreg awake;\nalways @(posedge clk or negedge resetn) if(!resetn) awake <= 1'b0; else awake <= 1'b1;", 1),
                        ("      if(init != 5'd0) begin", "      if(awake && init != 5'd0) begin", 1)):
    if s.count(old) != count:
        sys.exit(f"{p}: found {s.count(old)} times, expected {count}: {old!r}")
    s = s.replace(old, new)
open(p, "w", encoding="utf-8", newline="").write(s)
