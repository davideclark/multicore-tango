#!/bin/bash
# wsl -d Ubuntu-24.04 -- bash run_tests.sh: rescue.v against a model of the flash chip, and without a Pico, side by side
H=$(cd "$(dirname "$0")" && pwd); I=$HOME/multicore-build/iverilog; L=$(dirname "$(find "$I" -type f -name ivlpp | head -1)"); T=$(mktemp -d)
one(){ "$I/usr/bin/iverilog" -B"$L" -g2012 -DSIM -s "$1" -o "$T/$1" "$H/rescue.v" "$H/rescue_tb.v" && timeout 100 "$I/usr/bin/vvp" -M"$L" "$T/$1" | grep -v finish; }
cd "$T"; cp "$H"/../build-rescue/{font8x8,blank}.hex . || exit 1
screen(){ "$I/usr/bin/iverilog" -B"$L" -g2012 -DSIM -s tb -o s "$H/rescue.v" "$H/screen_tb.v" &&
  timeout 60 "$I/usr/bin/vvp" -M"$L" s | grep -v finish; cp screen.pbm "$H/../build-rescue/"; }        # python build.py --font first
one tb & one tb_alone & screen & wait
