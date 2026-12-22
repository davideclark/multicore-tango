# Flash layout: what is needed to decide it

**Status 2026-12-22: facts and open questions, no decision.** The Tang's flash is 8 MB (0x800000 = 8192 KB). Sizes below were measured from
the files on the PC unless marked otherwise.

## Known sizes

| Item | Real size | Space to reserve | Notes |
|---|---|---|---|
| One core, any machine | 907,418 bytes (0xDD89A) | 896 KB (0xE0000) | NanoMig v0.22 file; the Acorn cores hold the same amount, padded to 1 MB. Any design that uses block RAM (all the machines do) has this size |
| Beeb, Master, Electron, Atom, Amiga | | 4480 KB | 5 x 896 |
| C64 | | 896 KB | its ROMs are not known, see below |
| Kickstart 3.1 | 524,288 | 512 KB | today at 0x400000, inside the packed cores: must move |
| Kickstart 2.04 | 524,288 | 512 KB | at 0x780000 |
| Kickstart 1.3 | 262,144 | 512 KB, or 256 | at 0x700000 and again at 0x740000, as the core always copies 512 KB |
| Acorn ROM area | about 448 KB in use | 1024 KB | 0x500000-0x600000: Beeb/Master 512 KB (216 in use), Atom 128 (64), Electron 384 (168). The rest is empty or zeros |
| Rescue core | 577,178 bytes (0x8CE9A), measured with a stand-in | 576 KB (0x90000) | must be at address 0, and must not use block RAM: with it, 896 KB like the others |

`docs/usb-stick-updates.md` in acorn-tango gives 908,019 bytes for a core; the files here are 907,418. Both round to 0xE0000.

## The rescue core, measured 2026-12-22

`python fpga/rescue/measure.py` builds a stand-in (`rescue_probe.v`: Pico link, flash writer, CRC, text screen on HDMI, hand-over; never run on a board):

| Version | Plain | With compression asked for |
|---|---|---|
| Only a counter and the hand-over | 577,178 | 390,071 |
| Complete, memories in block RAM | 907,418 | 907,418 (Gowin leaves it uncompressed) |
| Complete, memories in logic (23% of the logic) | 577,178 | 577,178 (the same) |
| Complete, no memories, 128 characters of text | 577,178 | 577,178 (the same) |

- **Without block RAM a bitstream is 330 KB smaller,** as its block RAM part is left out. So the rescue core needs 576 KB, uncompressed.
- **Compression can't be counted on.** A compressed file names three byte values that stand for runs of zeros, so it seems to need values the design never uses. The
  minimal version has 76 of them; the complete ones have none, and nor have the four Acorn cores or NanoMig. (Worked out from the files, not from Gowin's documents;
  it fits all nine.) So compressed machine cores, way out 3 in acorn-tango's `docs/usb-stick-updates.md`, are out too.

## The sum

Six cores 5376 KB + rescue core 576 + Kickstarts and Acorn ROMs, of 8192 KB:

| | Room left |
|---|---|
| Kickstarts and Acorn ROMs as they are now (1536 + 1024) | **320 KB too much** |
| and Kickstart 1.3 stored once | **64 KB too much** |
| and the Electron's first 128 KB of ROM area (0x5A0000-0x5C0000, all zeros) not stored | 64 KB free |
| or the Acorn ROMs packed to what is in use | up to 512 KB free |

So everything fits, with two changes: Kickstart 1.3 once (Amiga core), and part of the empty Acorn ROM area left out (at least the Electron core).
"In use" was counted in 4 KB pages, and a zero area may still be needed to clear the machine's memory: the loader must then write the zeros itself.

## To measure or find out

1. ~~Rescue core size~~: measured, above. Still open: does a core without block RAM start and hand over on the board (it should: only the size differs)?
2. ~~Compression of the machine cores~~: ruled out, above.
3. **Start addresses:** does a core start from 0xE0000, 0x1C0000 and so on? So far the chain has only used whole megabytes.
4. **Amiga core in the chain:** it has no hand-over logic today (no `reconfig_n`, no next address) and v0.22+rtc uses 99% of the logic. Does it still fit and meet timing?
5. **Kickstart 3.1 at a new address:** `DEFAULT_FLASH_ADDR` in NanoMig's `top.sv` (a word address, 0x200000 now). A rebuild of the Amiga core.
6. **Kickstart 1.3 once:** the copy loop would have to read the same 256 KB twice.
7. **Acorn ROMs:** which areas each core really reads, and whether they can move.
8. **C64 core:** which core, does it run on this shield, and how much flash do its ROMs (BASIC, KERNAL, characters, 1541) take beside the bitstream?
9. **Clock chip:** the Acorn cores need the MS5351 programmed (135 and 24.576 MHz); it was off under NanoMig. Does NanoMig run with it on?
10. **Flash chip:** JEDEC ID 0B 40 17 on Multicore-1 (8 MB; 0B should be XTX). Still to find in its datasheet: erase block size and block lock (for protecting the rescue core).

Items 3, 4, 6 and 7 decide the most now. 4, 6 and 7 start on the PC; 3 needs the test board, Multicore-1.

## Fixed already

- All four Acorns, the Amiga, the C64 and all three Kickstarts stay (user).
- Another core doesn't take over the rescue core's job, and updates never write to the rescue core (user).
- Layout changes start with a backup of the whole 8 MB.
