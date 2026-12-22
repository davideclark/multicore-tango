#!/bin/bash
# Build one of acorn-tango's cores with our SD card bridge (the card stays in SD mode, so the Amiga can have it back).
#   wsl -d Ubuntu-24.04 -- bash /mnt/c/.../multicore-tango/fpga/acorn/build_acorn.sh atom|electron|beeb|master [options of build_core.sh]
# From Git Bash: MSYS_NO_PATHCONV=1 in front. Different cores can build at the same time.
# Works on a copy of acorn-tango's fpga folder at the commit below; output: fpga/out/acorn-<core>*.bin (git-ignored).
set -euo pipefail
core=${1:?core}; shift
COMMIT=${ACORN_COMMIT:-d537568}
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
AT=$(cd "$REPO/../acorn-tango" && pwd)
V=${VARIANT:+-$VARIANT}                 # VARIANT=<name>: a second build of a core beside the first, own folders and output name
W=$REPO/fpga/build-acorn/$core$V        # on C:, the Windows Gowin reads it
mkdir -p "$W"
rm -rf "$W/fpga/common" "$W/fpga/$core" "$W/fpga/out"
git -c safe.directory='*' -C "$AT" archive "$COMMIT" fpga | tar -x -C "$W"
python3 "$HERE/patch_acorn.py" "$W/fpga" "$core"
sed -i "s#^UP=.*#UP=$AT/upstream/TangNano20KMultiboot#; s#^WORK=.*#WORK=\$HOME/multicore-build/acorn/\$core_name$V#" "$W/fpga/build_core.sh"
grep -q "^WORK=\$HOME/multicore-build" "$W/fpga/build_core.sh"
# the chain of docs/flash-layout.md: Amiga 0x090000, Beeb 0x170000, Master, Electron, Atom, back to the Amiga (the rescue core
# at 0 only runs at power-on). NEXT=<8 hex digits> overrides. ROMS: the packed Acorn ROMs' flash address
case $core in beeb) n=00250000 ;; master) n=00330000 ;; electron) n=00410000 ;; atom) n=00090000 ;; esac
sed -i "s#^echo \"== local changes:\"#python3 '$HERE/patch_roms.py' $core ../src/mem_tang_20k.vhd ${ROMS:-5D0000}\n&#" "$W/fpga/build_core.sh"
grep -q "patch_roms.py' $core" "$W/fpga/build_core.sh" || { echo "ROM patch not added" >&2; exit 1; }
# the SDRAM's wires: safe and in the timing check. PLACE=0..2: another placement, if a build misses its timing
sed -i "s#^echo \"== local changes:\"#python3 '$HERE/patch_sdram.py' $core ${PLACE:-}\n&#" "$W/fpga/build_core.sh"
grep -q "patch_sdram.py' $core" "$W/fpga/build_core.sh" || { echo "SDRAM patch not added" >&2; exit 1; }
n=${NEXT:-$n}
sed -i "s/^\(  $core) .*next=\)[0-9]*/\1$n/" "$W/fpga/build_core.sh"
grep -q "^  $core) .*next=$n" "$W/fpga/build_core.sh" || { echo "next address not set" >&2; exit 1; }
mkdir -p "$HOME/multicore-build/acorn"
bash "$W/fpga/build_core.sh" "$core" "$@"
mkdir -p "$REPO/fpga/out"
for f in "$W"/fpga/out/"$core"*; do b=$(basename "$f"); cp -f "$f" "$REPO/fpga/out/acorn-$core$V${b#$core}"; done
ls -l "$REPO"/fpga/out/acorn-"$core$V"*
