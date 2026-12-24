#!/bin/bash
# The C64's hand-over in a simulator: wsl -d Ubuntu-24.04 -- bash run_tests.sh; iverilog is unpacked in ~/multicore-build
# "floating": the reader's reset lets go of the pins (as upstream has it); "driven": with patch_flash.py, as in the core.
# skew: the registers of the reader leave its reset up to so many ns apart.
H=$(cd "$(dirname "$0")" && pwd); I=$HOME/multicore-build/iverilog; L=$(dirname "$(find "$I" -type f -name ivlpp | head -1)"); T=$(mktemp -d)
git -c safe.directory='*' -C "$H/../../../C64Nano" show ab2c993:src/misc/flash_dspi.v > "$T/floating.v"
cp "$T/floating.v" "$T/driven.v"; python3 "$H/patch_flash.py" "$T/driven.v" || exit 1
git -c safe.directory='*' -C "$H/../.." show 29313d8:fpga/c64/patch_flash.py > "$T/old.py"; cp "$T/floating.v" "$T/update27.v"; python3 "$T/old.py" "$T/update27.v" || exit 1
one() {   # <version> <half a clock> <in the middle of reads> <level the line goes to> <after ns> <skew>
  (for i in $(seq 0 119); do "$I/usr/bin/vvp" -M"$L" "$T/$1-$2" +ph=$((i * 7 / 10)).$((i * 7 % 10)) +off=$((i * 16)) +mid=$3 +fl=$4 +rise=$5 +skew=$6; done) > "$T/o-$1-$2-$3-$4-$5-$6"
  echo "$1, half a clock $2 ns, reads $3, let go: $4 after $5 ns, skew $6: $(grep -c "can load" "$T/o-$1-$2-$3-$4-$5-$6") load, $(grep -c "CAN'T" "$T/o-$1-$2-$3-$4-$5-$6") hang, $(grep -c '100 reads, 0 wrong' "$T/o-$1-$2-$3-$4-$5-$6") read right"
}
for v in update27 driven once; do for half in 7.797 9.259; do
  if [ $v = driven ]; then o="-DPINS -Ptb.AGAIN=1"; else o="-DOLDPINS"; fi
  "$I/usr/bin/iverilog" -B"$L" -g2012 $o -Ptb.HALF=$half -Ptb.HOLD=56 -o "$T/$v-$half" "$H/../nanomig/handover.v" "$T/${v/once/driven}.v" "$H/flash_tb.v" || exit 1
done; done
for v in update27 driven once; do for half in 7.797 9.259; do
  for w in "0 1 0 0" "1 1 300 0" "0 0 100 0" "1 0 100 0" "0 1 0 1" "1 1 0 1" "0 1 0 3" "1 0 100 3"; do one $v $half $w & done; wait
done; done
