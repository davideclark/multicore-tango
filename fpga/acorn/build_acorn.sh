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
W=$REPO/fpga/build-acorn/$core          # on C:, the Windows Gowin reads it
mkdir -p "$W"
rm -rf "$W/fpga/common" "$W/fpga/$core" "$W/fpga/out"
git -c safe.directory='*' -C "$AT" archive "$COMMIT" fpga | tar -x -C "$W"
python3 "$HERE/patch_acorn.py" "$W/fpga" "$core"
sed -i "s#^UP=.*#UP=$AT/upstream/TangNano20KMultiboot#; s#^WORK=.*#WORK=\$HOME/multicore-build/acorn/\$core_name#" "$W/fpga/build_core.sh"
grep -q "^WORK=\$HOME/multicore-build" "$W/fpga/build_core.sh"
mkdir -p "$HOME/multicore-build/acorn"
bash "$W/fpga/build_core.sh" "$core" "$@"
mkdir -p "$REPO/fpga/out"
for f in "$W"/fpga/out/"$core"*; do cp -f "$f" "$REPO/fpga/out/acorn-$(basename "$f")"; done
ls -l "$REPO"/fpga/out/acorn-"$core"*
