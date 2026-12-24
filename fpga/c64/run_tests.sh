#!/bin/bash
# The C64's hand-over in a simulator: wsl -d Ubuntu-24.04 -- bash run_tests.sh; iverilog is unpacked in ~/multicore-build
# "floating": the reader's reset lets go of the pins (as upstream has it); "driven": with patch_flash.py, as in the core.
H=$(cd "$(dirname "$0")" && pwd); I=$HOME/multicore-build/iverilog; L=$(dirname "$(find "$I" -type f -name ivlpp | head -1)"); T=$(mktemp -d)
git -c safe.directory='*' -C "$H/../../../C64Nano" show ab2c993:src/misc/flash_dspi.v > "$T/floating.v"
cp "$T/floating.v" "$T/driven.v"; python3 "$H/patch_flash.py" "$T/driven.v" || exit 1
one() {   # <floating|driven> <half a clock> <hold> <in the middle of reads> <level the line goes to> <after ns>
  local f=$T/$1-$2-$3
  (for i in $(seq 0 59); do "$I/usr/bin/vvp" -M"$L" "$f" +ph=$((i * 7 / 10)).$((i * 7 % 10)) +off=$((i * 16)) +mid=$4 +fl=$5 +rise=$6 | grep -v finish; done) |
    sort | uniq -c | tr -s ' ' | tr '\n' ';' | sed "s/^/$1, half a clock $2 ns, hold $3, reads $4, let go: $5 after $6 ns:/"; echo
}
for v in floating driven; do for half in 7.797 9.259; do for hold in 4 48; do
  "$I/usr/bin/iverilog" -B"$L" -g2012 $([ $v = driven ] && echo -DPINS) -Ptb.HALF=$half -Ptb.HOLD=$hold -o "$T/$v-$half-$hold" "$H/../nanomig/handover.v" "$T/$v.v" "$H/flash_tb.v" || exit 1
done; done; done
for v in floating driven; do for half in 7.797 9.259; do for hold in 4 48; do
  for w in "0 1 0" "1 1 0" "1 1 300" "0 0 100" "1 0 100" "0 0 500"; do one $v $half $hold $w & done; wait
done; done; done
