# Amiga picture for TVs that refuse 28 MHz (test 5, 2027-01-01)

The Amiga core sends a picture labelled 576p at about 28.4 MHz instead of 27 MHz. A friend's fairly old Panasonic TV shows "no signal". With this change it says 576p, and Battle Squadron
plays with steady picture and sound (user). The story of the five tests: `../for-android.md`, entry F.

## How it works

- Amiga clock 28.125 MHz (27 x 25 / 8, and / 3), HDMI clock 27 MHz from the board's crystal. The Amiga runs about 1% slower than in the normal core.
- HDMI: 873 clocks x 625 lines for the Amiga's 908 x 626. `cea_linebuf.v` holds four lines in between and skips one hidden line of the Amiga in every frame.
- A frame then lacks 46.68 clocks. Blanking lines get one extra clock each: 47 a frame for 1700 frames, then 46 for 800 (`RUN_LONG`, `RUN_SHORT` in `hdmi.sv`), so the average is right.

What that TV taught us:

| Tried | On the TV |
|---|---|
| 46 or 47 extra clocks, changing from frame to frame (tests 1-3) | the whole picture judders |
| always 47, and one line left out every 55 s (test 4) | steady, but black for a moment every 52-57 s |
| 47 and 46 in long runs, no line left out (test 5) | steady |

## Using it

- `test5.patch` belongs on https://github.com/freand76/NanoMig, commit `6406e2baf67130d4502d5c2676d68a72bcd07a2c` (branch `adapt_for_yosys_nextpnr`): `git apply test5.patch`.
- Built on the Mac with OSS CAD Suite 2027-01-01 and Homebrew's `tcl-tk` (both first on the PATH): `cd src/yosys && make`, about 3 minutes. Then, into the Tang's RAM only:
  `openFPGALoader -b tangnano20k --write-sram build/tang_nano20k/nanomig.fs`. A power-off brings the board's own cores back.
- **Only for the test, not for our own cores:** Kickstart always 1.3, read from flash 0x700000 where our boards hold it once; the changes in `src/yosys`, `update_xml.tcl` and `audio_clock_regeneration_packet.sv` (for the open tools). It has no hand-over.
- For `a5-h` and the normal Amiga core on the PC: take `amigaclks.v`, `hdmi.sv`, `cea_linebuf.v` and the video part of `top.sv`. It costs memory blocks (28 of 46 used here in all); the normal core is 99% full, so it may not fit there.

## Still wrong or not tried

- Interlaced screens get one clock a frame too many and would drift: in `hdmi.sv`, `quota` must count from `idx + 48` there, as 625-line frames have 48 blanking lines. Found in simulation, not fixed.
- NTSC is expected to roll slowly.
- Games with uneven line or frame lengths restart the picture in every frame, as `video_analyzer.v` is unchanged.
- When a game starts: a white screen with two lines near the bottom, until the title screen.
- Not tried: our own monitors, other TVs, more games, replugging HDMI with test 5.

## Where it comes from

The idea, the frame numbers and `cea_linebuf.v` are from the `v17` patch in https://github.com/MiSTle-Dev/NanoMig/issues/149 (`NanoMig-cta861-tests.zip`), carried over to newer code. Ours are the way the extra clocks are spread and the
buffer's picture height. The rest is NanoMig's and the open-tools branch's code; their terms apply.
