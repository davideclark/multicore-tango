#!/bin/bash
# Old and patched SDRAM controller with ever slower data wires (WSL, GHDL): bash fpga/acorn/sim/sdram.sh
cd "$(dirname "$0")"
B=${1:-../../../../acorn-tango}/upstream/TangNano20KMultiboot/BeebFpga/src
D=$(mktemp -d)
for v in old new; do
  mkdir "$D/$v"; cp "$B/gowin/tang20k/src/sdramctl.vhd" "$D/$v/"; chmod u+w "$D/$v/sdramctl.vhd"
  [ $v = new ] && { python3 ../patch_sdram.py --only "$D/new/sdramctl.vhd" || exit 1; }
  ( cd "$D/$v" && ghdl -a --std=08 -frelaxed "$OLDPWD/$B/common/library/common.vhd" sdramctl.vhd "$OLDPWD/sdram_tb.vhd" ) || exit 1
done
one() {   # version, picoseconds of the data wires out, and in
  ( cd "$D/$1" && echo "$1 out $2 ps, in $3 ps: $(ghdl -r --std=08 -frelaxed sdram_tb -gDQ_PS=$2 -gIN_PS=$3 2>&1 | grep -v metavalue | tail -1 | sed 's/.*: *//')" )
}
for v in old new; do
  for ps in 4500 6500 7300 7500 8500 12000 16000 18000; do one $v $ps 5000 & done
  for ps in 3000 4000 5800 6100 6600; do one $v 6500 $ps & done
done | sort
wait; rm -rf "${D:?}"
