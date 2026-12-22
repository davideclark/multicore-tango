#!/bin/bash
# wsl -d Ubuntu-24.04 -- bash run_tests.sh; iverilog is unpacked in ~/multicore-build
H=$(cd "$(dirname "$0")" && pwd); I=$HOME/multicore-build/iverilog; L=$(dirname "$(find "$I" -type f -name ivlpp | head -1)"); T=$(mktemp -d)
run(){ "$I/usr/bin/iverilog" -B"$L" -g2012 -o "$T/t" "$@" && "$I/usr/bin/vvp" -M"$L" "$T/t" | grep -v finish; }
echo "hand-over command:"; run "$H/handover.v" "$H/handover_tb.v"
"$I/usr/bin/iverilog" -B"$L" -g2012 -o "$T/f" "$H/handover.v" "$HOME/nanomig-rtc/src/misc/flash_dspi.v" "$H/flash_tb.v" || exit 1
echo "flash chip left as NanoMig leaves it:"; "$I/usr/bin/vvp" -M"$L" "$T/f" +use=0 | grep -v finish
echo "with the hand-over's resets, 60 clock phases:"; for i in $(seq 0 59); do "$I/usr/bin/vvp" -M"$L" "$T/f" +ph=$((i * 7 / 10)).$((i * 7 % 10)) | grep -v finish; done | sort | uniq -c
