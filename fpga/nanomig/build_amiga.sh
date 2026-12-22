#!/bin/bash
# Build the Amiga core for the flash chain, in WSL, with upstream's own Gowin (1.9.12.04 Linux):
#   wsl -d Ubuntu-24.04 -- bash <repo as /mnt/c/...>/fpga/nanomig/build_amiga.sh <name> [nomidi] [place1|place2] [patch_nanomig.py's options]
# nomidi leaves MIDI out, placeN is Gowin's place_option. Without options: unchanged, for comparison. Output: fpga/out/amiga-<name>.bin/.fs/.rpt.txt (git-ignored).
# The source is amiga-tango's local/rtc-v0.22 (9c75220), cloned from ~/nanomig-rtc; neither that nor amiga-tango is changed.
set -euo pipefail
name=${1:?name}; shift
opts=""; place=""
while [ $# -gt 0 ] && [ "${1#--}" = "$1" ]; do
  case $1 in nomidi) opts=nomidi ;; place[0-9]) place=${1#place} ;; *) echo "unknown: $1" >&2; exit 1 ;; esac; shift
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
unset DISPLAY WAYLAND_DISPLAY
export QT_QPA_PLATFORM=offscreen PATH=$HOME/gowin-1.9.12.04/IDE/bin:$PATH LD_LIBRARY_PATH=$HOME/gowin-1.9.12.04/IDE/lib
start=$(date +%s)
LD_PRELOAD=/lib/x86_64-linux-gnu/libfreetype.so.6 gw_sh scripts/build.tcl nano20k aga rtc $opts > "$W/build.log" 2>&1 || true
b=impl/pnr/nanomig_tang_nano20k_aga_rtc${opts:+_$opts}
echo "== $name: $(( $(date +%s) - start )) s"
[ -f $b.bin ] || { echo "BUILD FAILED"; grep -i 'error' "$W/build.log" | head -20; tail -5 "$W/build.log"; exit 1; }
for x in bin fs rpt.txt tr; do [ -f $b.$x ] && cp -f $b.$x "$OUT/amiga-$name.$x"; done
grep -E '^ *(Logic|Register|CLS|BSRAM) ' $b.rpt.txt || true
grep -a -m1 'MultiBootSPIAddr' $b.fs || true
