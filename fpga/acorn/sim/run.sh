#!/bin/bash
# Simulate our Acorn card bridge with the timing of each core: bash fpga/acorn/sim/run.sh [path of acorn-tango] (WSL, GHDL).
cd "$(dirname "$0")"
AT=${1:-../../../../acorn-tango}
D=$(mktemp -d)
one() {   # name, generics
  local n=$1; shift
  mkdir "$D/$n"
  { ghdl -a --std=08 -frelaxed --workdir="$D/$n" "$AT/fpga/common/acorn_spi_slave.vhd" ../sd_host.vhd ../spi_card_port.vhd \
      ../acorn_sdc.vhd sd_card_model.vhd acorn_sdc_tb.vhd &&
    ghdl -r --std=08 -frelaxed --workdir="$D/$n" acorn_sdc_tb "$@" --assert-level=error --stop-time=2000ms; } > "$D/$n.log" 2>&1
  if grep -q PASS "$D/$n.log"; then echo "$n: PASS"; else echo "$n: FAILED"; grep -v 'metavalue' "$D/$n.log" | tail -${LINES_SHOWN:-12}; fi
}
one atom     -gCLK_HZ=27000000 -gCORE_HZ=32000000 -gHALF=2 -gLATE=2 -gGAP=10 -gAVR=true &
one electron -gCLK_HZ=27000000 -gCORE_HZ=48000000 -gHALF=3 -gLATE=0 -gGAP=48 -gAVR=false &
one beeb     -gCLK_HZ=48000000 -gCORE_HZ=48000000 -gHALF=3 -gLATE=0 -gGAP=48 -gAVR=false &
wait
[ -n "$KEEP" ] && echo "$D" || rm -rf "$D"
