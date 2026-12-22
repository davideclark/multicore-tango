#!/bin/bash
# wsl -d Ubuntu-24.04 -- bash run_tests.sh; iverilog is unpacked in ~/multicore-build
H=$(cd "$(dirname "$0")" && pwd); I=$HOME/multicore-build/iverilog; L=$(dirname "$(find "$I" -type f -name ivlpp | head -1)"); T=$(mktemp -d)
run(){ local t; t=$(mktemp -p "$T"); "$I/usr/bin/iverilog" -B"$L" -g2012 -o "$t" "$@" && "$I/usr/bin/vvp" -M"$L" "$t" | grep -v finish; }
echo "hand-over command:"; run "$H/handover.v" "$H/handover_tb.v"
"$I/usr/bin/iverilog" -B"$L" -g2012 -o "$T/f" "$H/handover.v" "$HOME/nanomig-rtc/src/misc/flash_dspi.v" "$H/flash_tb.v" || exit 1
echo "flash chip left as NanoMig leaves it:"; "$I/usr/bin/vvp" -M"$L" "$T/f" +use=0 | grep -v finish
echo "with the hand-over's resets, 60 clock phases:"; for i in $(seq 0 59); do "$I/usr/bin/vvp" -M"$L" "$T/f" +ph=$((i * 7 / 10)).$((i * 7 % 10)) | grep -v finish; done | sort | uniq -c
echo "serial buffer in block RAM against the one in logic:"; S=$HOME/nanomig-rtc/src/misc/io_fifo.v
sed 's/module io_fifo/module fifo_logic/' "$S" > "$T/a.v"; (echo '`define UART_FIFO_BSRAM'; sed 's/module io_fifo/module fifo_bsram/' "$S") > "$T/b.v"
for d in 4 6; do run -Ptb.D=$d "$T/a.v" "$T/b.v" "$H/fifo_tb.v" & done; wait
