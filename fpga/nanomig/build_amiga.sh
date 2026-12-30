#!/bin/bash
# Build the Amiga core for the flash chain, in WSL, with upstream's own Gowin (1.9.12.04 Linux):
#   wsl -d Ubuntu-24.04 -- bash <repo as /mnt/c/...>/fpga/nanomig/build_amiga.sh <name> [a500] [nomidi] [syn] [place1|place2] [option=value ...] [patch_nanomig.py's options]
# syn: only synthesis and its cell count (which tells whether it will fit). option=value: a Gowin option, e.g. opt_goal=area.
# a500: the core with the exact 68000 (FX68K; no AGA, no 68020: docs/core-68000.md) instead of the A1200 one.
# nomidi leaves MIDI out, placeN is Gowin's place_option. Without options: unchanged, for comparison. Output: fpga/out/amiga-<name>.bin/.fs/.rpt.txt (git-ignored).
# The source is amiga-tango's local/rtc-v0.22 (9c75220), cloned from ~/nanomig-rtc; neither that nor amiga-tango is changed.
set -euo pipefail
name=${1:?name}; shift
opts=""; aga=aga; place=""; more=""; syn=""
while [ $# -gt 0 ] && [ "${1#--}" = "$1" ]; do
  case $1 in nomidi) opts=nomidi ;; a500) aga= ;; syn) syn=1 ;; *=*) more="$more\\nset_option -${1%%=*} ${1#*=}" ;; place[0-9]) place=${1#place} ;; *) echo "unknown: $1" >&2; exit 1 ;; esac; shift
done
HERE=$(cd "$(dirname "$0")" && pwd); OUT=$HERE/../out; SRC=${NANOMIG_SRC:-$HOME/nanomig-rtc}; COMMIT=9c75220
W=$HOME/multicore-build/amiga-$name
rm -rf "$W"; mkdir -p "$(dirname "$W")" "$OUT"
git clone -q "$SRC" "$W"; git -C "$W" checkout -q "$COMMIT"
[ $# -gt 0 ] && python3 "$HERE/patch_nanomig.py" "$W" "$@"
cd "$W/src"
# the branch leaves MIDI's pins in the pin file
[ -n "$opts" ] && sed -i '/"midi_/d' tang/nano20k/nanomig_hdmi.cst
[ -n "$place" ] && sed -i "s/^set_option_int -multi_boot .*/&\nset_option_int -place_option $place/" scripts/build.tcl
[ -n "$more" ] && sed -i "s/^set_option_int -multi_boot .*/&$more/" scripts/build.tcl
[ -n "$syn" ] && sed -i 's/^    run all$/    run syn/' scripts/build.tcl
unset DISPLAY WAYLAND_DISPLAY
export QT_QPA_PLATFORM=offscreen PATH=$HOME/gowin-1.9.12.04/IDE/bin:$PATH LD_LIBRARY_PATH=$HOME/gowin-1.9.12.04/IDE/lib
start=$(date +%s)
LD_PRELOAD=/lib/x86_64-linux-gnu/libfreetype.so.6 gw_sh scripts/build.tcl nano20k $aga rtc $opts > "$W/build.log" 2>&1 || true
b=impl/pnr/nanomig_tang_nano20k${aga:+_aga}_rtc${opts:+_$opts}
echo "== $name: $(( $(date +%s) - start )) s"
cells=$(grep -hoE '^ *LUT[1-4] ' impl/gwsynthesis/*.vg | wc -l || true); big=$(grep -hoE '^ *LUT5 ' impl/gwsynthesis/*.vg | wc -l || true)
echo "  cells after synthesis: $((cells + 2 * big)) (up to 17462 fitted, 17501 and more didn't)"
[ -n "$syn" ] && exit 0
[ -f $b.bin ] || { echo "BUILD FAILED"; grep -i 'error' "$W/build.log" | head -20; tail -5 "$W/build.log"; exit 1; }
for x in bin fs rpt.txt tr; do [ -f $b.$x ] && cp -f $b.$x "$OUT/amiga-$name.$x"; done
grep -E '^ *(Logic|Register|CLS|BSRAM) ' $b.rpt.txt || true
grep -a -m1 'MultiBootSPIAddr' $b.fs || true
