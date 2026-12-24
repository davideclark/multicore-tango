#!/bin/bash
# Simulate our Acorn card bridge with the timing of each core: bash fpga/acorn/sim/run.sh [path of acorn-tango] (WSL, GHDL).
cd "$(dirname "$0")"
AT=${1:-../../../../acorn-tango}
D=$(mktemp -d)
one() { bench acorn_sdc_tb "$@" & bench acorn_share_tb "$1-shared-1" "${@:2}" -gPART=1 & bench acorn_share_tb "$1-shared-2" "${@:2}" -gPART=2 & wait; }
bench() {   # test bench, name, generics
  local t=$1 n=$2; shift 2
  mkdir "$D/$n"
  { ghdl -a --std=08 -frelaxed --workdir="$D/$n" "$AT/fpga/common/acorn_spi_slave.vhd" ../sd_host.vhd ../spi_card_port.vhd \
      ${SDC:-../acorn_sdc.vhd} sd_card_model.vhd $t.vhd &&
    ghdl -r --std=08 -frelaxed --workdir="$D/$n" $t "$@" --assert-level=error --stop-time=2000ms; } > "$D/$n.log" 2>&1
  if grep -q PASS "$D/$n.log"; then echo "$n: PASS $(grep -o "Acorn's longest.*" "$D/$n.log")"; else echo "$n: FAILED"; grep -v 'metavalue' "$D/$n.log" | tail -${LINES_SHOWN:-12}; fi
}
one atom     -gCLK_HZ=27000000 -gCORE_HZ=32000000 -gHALF=2 -gLATE=2 -gGAP=10 -gAVR=true &
one electron -gCLK_HZ=27000000 -gCORE_HZ=48000000 -gHALF=3 -gLATE=0 -gGAP=48 -gAVR=false &
one beeb     -gCLK_HZ=48000000 -gCORE_HZ=48000000 -gHALF=3 -gLATE=0 -gGAP=48 -gAVR=false &
wait
[ -n "$KEEP" ] && echo "$D" || rm -rf "$D"
