#!/bin/bash
# The C64's memory controller, original and patched, in a simulator: wsl -d Ubuntu-24.04 -- bash sdram.sh
H=$(cd "$(dirname "$0")" && pwd); I=$HOME/multicore-build/iverilog; L=$(dirname "$(find "$I" -type f -name ivlpp | head -1)"); T=$(mktemp -d)
git -c safe.directory='*' clone -q "$H/../../../C64Nano" "$T/c" && git -C "$T/c" checkout -q ab2c993; cp "$T/c/src/sdram8.v" "$T/original.v"
python3 "$H/patch_c64.py" "$T/c" "" --next 0 --roms 0x660000 --sdram > /dev/null; cp "$T/c/src/sdram8.v" "$T/patched.v"
echo 'module ODDR #(parameter TXCLK_POL=0, INIT=0)(output Q0, Q1, input D0, D1, TX, CLK); endmodule' > "$T/oddr.v"
for v in original patched; do echo "== $v"
  for d in "0.5 0.5" "0.5 2" "0.5 4" "0.5 6" "3 1" "6 1" "9 1" "12 1"; do set -- $d
    ( "$I/usr/bin/iverilog" -B"$L" -g2012 -Ptb.WAY=$1 -Ptb.BACK=$2 -o "$T/$v$1$2" "$T/$v.v" "$T/oddr.v" "$H/sdram_tb.v" && "$I/usr/bin/vvp" -M"$L" "$T/$v$1$2" | grep -v finish ) > "$T/$v.$1.$2.txt" 2>&1 &
  done; wait; cat "$T/$v".*.txt; done
