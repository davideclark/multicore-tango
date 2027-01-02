# Amiga picture for TVs that refuse 28 MHz (test 12, 2027-01-02)

The Amiga core sends a picture labelled 576p at about 28.4 MHz instead of 27 MHz. A friend's fairly old Panasonic TV shows "no signal". With this change SWIV, Battle Squadron and Xenon 2 (floppies, Kickstart 1.3) start and play on it
(user). All tests: `../for-android.md`, entry F.

## How it works

- **A standard 576p frame, 864 x 625 clocks at 27 MHz**, sent with mode number 17. The HDMI clock comes from the board's crystal.
- **Amiga clock 28.42105 MHz**, made from the HDMI clock (135 MHz x 12 / 19 = 85.263, and / 3; a real PAL Amiga: 28.37516). 313 Amiga lines then take 539,988 HDMI clocks, and a standard frame has 540,000.
- `cea_linebuf.v` holds four lines between the two. The missing 12 clocks come off the blanking lines (863 clocks each, some one longer), in long runs, so the frame length changes by one clock twice in 50 s only.
- **The Amiga's frames stay even** (`agnus_beamcounter.v`): games that write the beam position (VPOSW, VHPOSW) no longer move it, and without interlace every PAL frame has 313 lines. Before, one such write gave a 569-line frame.
- If the Amiga's picture still restarts, the data lines go quiet for half a second so that the TV starts afresh, and 4 s later one line is left out, once.
- `sysctrl.v` answers as the normal Amiga core (0xB0), so the apps start floppy titles on it.

What that TV taught us:

| Tried | On the TV |
|---|---|
| frame length changing by a clock from frame to frame (tests 1-3) | the whole picture judders |
| one line left out every 55 s (test 4) | steady, but black for a moment every 52-57 s |
| length changing only in long runs (test 5) | steady in play; white or shifted picture when a game starts |
| going quiet after a restart, 625 lines always, one line left out after it (tests 6-8) | the same at a game's start |
| even Amiga frames (test 11) | the same at a game's start |
| and a standard 864 x 625 frame (test 12) | right at the start too |

With rulers in the picture (test 10) the core's own position was right while the TV showed it about 65% of a screen too low: the TV had locked on in the wrong place.

## The four blocks at the top left

They count the picture's restarts, for testing: green = 1, red = 0, highest bit on the left, back to 0 after 15. Take them out of a version for daily use (end of `cea_linebuf.v`). Seen on 2027-01-02: 9 after SWIV's first start and a game,
12 after its second, still 12 after playing on, 14 after Battle Squadron, 0 (16) after Xenon 2. So 2 or 3 restarts at a start, none while SWIV was played.

## Using it

- `test12.patch` belongs on https://github.com/freand76/NanoMig, commit `6406e2baf67130d4502d5c2676d68a72bcd07a2c` (branch `adapt_for_yosys_nextpnr`): `git apply test12.patch`.
- Built on the Mac with OSS CAD Suite 2027-01-01 and Homebrew's `tcl-tk` (both first on the PATH): `cd src/yosys && make`. Check that every clock passes in `nextpnr.log`; if not, take another `--seed`. Then, into the Tang's RAM only:
  `openFPGALoader -b tangnano20k --write-sram build/tang_nano20k/nanomig.fs`. A power-off brings the board's own cores back.
- While it runs, the saved machine must be the Amiga (`machine amiga`), or the apps ask for a change it can't make. Before the power-off choose a machine the TV can show.
- **Only for the test, not for our own cores:** Kickstart always 1.3, read from flash 0x700000 where our boards hold it once; the changes in `src/yosys`, `update_xml.tcl` and `audio_clock_regeneration_packet.sv` (for the open tools). It has no
  hand-over to the other machines.
- For `a5-h` and the normal Amiga core on the PC: take `amigaclks.v`, `hdmi.sv`, `cea_linebuf.v`, `agnus_beamcounter.v` and the video part of `top.sv`. It costs memory blocks; the normal core is 99% full, so it may not fit there.

## Still wrong or not tried

- A short black flicker was seen once, at SWIV's first start. Probably the half second of quiet after a restart; not proved.
- **Screen must be Standard or Wide.** Overscan (768 dots) gives no picture on that TV; it is to be taken out of the menu (`../for-android.md`, F).
- What restarts the picture at a game's start isn't known.
- The first 1 to 3 lines of the picture show old data (simulation).
- Programs that rely on writing the beam position, or on 312-line frames, may behave differently.
- NTSC and interlace: only simulated. Not tried: our own monitors, other TVs, WHDLoad, long play, replugging HDMI with test 12.

## Where it comes from

The idea, the first frame numbers and `cea_linebuf.v` are from the `v17` patch in https://github.com/MiSTle-Dev/NanoMig/issues/149 (`NanoMig-cta861-tests.zip`), carried over to newer code. Ours are the standard frame, the Amiga clock made from the HDMI
clock, the way the spare clocks are spread, the even Amiga frames and the restarts. The rest is NanoMig's and the open-tools branch's code; their terms apply.
