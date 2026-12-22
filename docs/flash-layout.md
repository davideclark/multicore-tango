# Flash layout: what is needed to decide it

**Status 2026-12-22: facts and open questions, no decision.** The Tang's flash is 8 MB (0x800000 = 8192 KB). Sizes below were measured from
the files on the PC unless marked otherwise.

## Known sizes

| Item | Real size | Space to reserve | Notes |
|---|---|---|---|
| One core, any machine | 907,418 bytes (0xDD89A) | 896 KB (0xE0000) | NanoMig v0.22 file; the Acorn cores hold the same amount, padded to 1 MB. Uncompressed size doesn't depend on the design |
| Beeb, Master, Electron, Atom, Amiga | | 4480 KB | 5 x 896 |
| C64 | | 896 KB | assumed uncompressed; its ROMs are not known, see below |
| Kickstart 3.1 | 524,288 | 512 KB | today at 0x400000, inside the packed cores: must move |
| Kickstart 2.04 | 524,288 | 512 KB | at 0x780000 |
| Kickstart 1.3 | 262,144 | 512 KB, or 256 | at 0x700000 and again at 0x740000, as the core always copies 512 KB |
| Acorn ROM area | about 448 KB in use | 1024 KB | 0x500000-0x600000: Beeb/Master 512 KB (216 in use), Atom 128 (64), Electron 384 (168). The rest is empty or zeros |
| Rescue core | **not known** | ? | must be at address 0 |

`docs/usb-stick-updates.md` in acorn-tango gives 908,019 bytes for a core; the files here are 907,418. Both round to 0xE0000.

## The sum

| | Free of 8192 KB |
|---|---|
| Six cores, Kickstarts and Acorn ROMs as they are now | 256 KB, in two pieces |
| and Kickstart 1.3 stored once | 512 KB |
| and the Acorn ROMs packed to what is in use | up to 1088 KB |

The last row is new (not in acorn-tango's design). It would hold even an **uncompressed** rescue core (896 KB), but needs the ROM loader
patched in all four Acorn cores, and "in use" was counted in 4 KB pages: whether every zero area is really unneeded has to be checked.

## To measure or find out

1. **Rescue core:** build a nearly empty core with the Pico link, plain and compressed. How big, does the compressed one start from flash, does it hand over?
2. **Compression of the machine cores:** size of each, compressed. Today's Acorn builds have `COMPRESS` off. Only needed if 1 isn't enough.
3. **Start addresses:** does a core start from 0xE0000, 0x1C0000 and so on? So far the chain has only used whole megabytes.
4. **Amiga core in the chain:** it has no hand-over logic today (no `reconfig_n`, no next address) and v0.22+rtc uses 99% of the logic. Does it still fit and meet timing?
5. **Kickstart 3.1 at a new address:** `DEFAULT_FLASH_ADDR` in NanoMig's `top.sv` (a word address, 0x200000 now). A rebuild of the Amiga core.
6. **Kickstart 1.3 once:** the copy loop would have to read the same 256 KB twice.
7. **Acorn ROMs:** which areas each core really reads, and whether they can move.
8. **C64 core:** which core, does it run on this shield, and how much flash do its ROMs (BASIC, KERNAL, characters, 1541) take beside the bitstream?
9. **Clock chip:** the Acorn cores need the MS5351 programmed (135 and 24.576 MHz); it was off under NanoMig. Does NanoMig run with it on?
10. **Flash chip:** JEDEC ID 0B 40 17 on Multicore-1 (8 MB; 0B should be XTX). Still to find in its datasheet: erase block size and block lock (for protecting the rescue core).

Items 1, 3 and 4 decide the most, so they come first. 1 and 4 start as builds on the PC; 3 needs the test board, Multicore-1.

## Fixed already

- All four Acorns, the Amiga, the C64 and all three Kickstarts stay (user).
- Another core doesn't take over the rescue core's job, and updates never write to the rescue core (user).
- Layout changes start with a backup of the whole 8 MB.
