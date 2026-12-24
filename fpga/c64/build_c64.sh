#!/bin/bash
# Build the C64 core in WSL with Gowin 1.9.12.04 (as build_amiga.sh does); several names can run at once:
#   wsl -d Ubuntu-24.04 -- bash <repo as /mnt/c/...>/fpga/c64/build_c64.sh <name> [ezflash] [place<n>] [patch_c64.py's options]
# In use in the chain: --next 0x000000 --roms 0x660000. Without options: unchanged, for comparison. placeN is Gowin's place_option (upstream: 2).
# Source: ../C64Nano (github.com/MiSTle-Dev/C64Nano), cloned at COMMIT into ~/multicore-build; the checkout itself is never changed.
# Without ezflash: dual SID, modem, MIDI. With it: one SID, EasyFlash save. Output: fpga/out/c64-<name>.bin/.fs/.rpt.txt/.tr (git-ignored).
set -euo pipefail
name=${1:?name}; shift; variant=""; place=""
while [ $# -gt 0 ] && [ "${1#--}" = "$1" ]; do
  case $1 in ezflash) variant=ezflash ;; place[0-9]) place=${1#place} ;; *) echo "unknown: $1" >&2; exit 1 ;; esac; shift
done
case $name in *[!A-Za-z0-9_-]*) echo "name: letters, digits, - and _ only" >&2; exit 1 ;; esac
script=build${variant:+_tn20k_$variant}
HERE=$(cd "$(dirname "$0")" && pwd); OUT=$HERE/../out; SRC=${C64_SRC:-$HERE/../../../C64Nano}; COMMIT=ab2c993
W=$HOME/multicore-build/c64-$name
[ -e "$W" ] && { echo "$W exists: use another name"; exit 1; }
mkdir -p "$(dirname "$W")" "$OUT"
git -c safe.directory='*' clone -q --no-hardlinks "$SRC" "$W"; git -C "$W" checkout -q "$COMMIT"
[ $# -gt 0 ] && python3 "$HERE/patch_c64.py" "$W" "$variant" "$@"
cd "$W/src"
[ -n "$place" ] && sed -i "s/^set_option -place_option .*/set_option -place_option $place/" scripts/$script.tcl
unset DISPLAY WAYLAND_DISPLAY
export QT_QPA_PLATFORM=offscreen PATH=$HOME/gowin-1.9.12.04/IDE/bin:$PATH LD_LIBRARY_PATH=$HOME/gowin-1.9.12.04/IDE/lib
start=$(date +%s)
LD_PRELOAD=/lib/x86_64-linux-gnu/libfreetype.so.6 gw_sh scripts/$script.tcl > "$W/build.log" 2>&1 || true
echo "== $name: $(( $(date +%s) - start )) s"
# Does the video chip's wait signal reach the processor? (patch_c64.py: RDY)
v=$(ls impl/gwsynthesis/*.vg | head -1); awk '/^  cpu_6510 cpu/{x=1} x{print} x&&/\);/{exit}' "$v" | grep -q baLoc && echo "wait signal: connected" || echo "WAIT SIGNAL OF THE PROCESSOR NOT CONNECTED"
b=$(ls impl/pnr/*.fs 2>/dev/null | head -1); b=${b%.fs}
[ -n "$b" ] || { echo "BUILD FAILED"; grep -i 'error' "$W/build.log" | head -20; tail -5 "$W/build.log"; exit 1; }
for x in bin fs rpt.txt tr timing_paths; do [ -f "$b.$x" ] && cp -f "$b.$x" "$OUT/c64-$name.$x"; done
ls -l impl/pnr | awk '{print "  "$5,$9}'
grep -E '^ *(Logic|Register|CLS|BSRAM|DSP|I/O Port) ' "$b.rpt.txt" || true
