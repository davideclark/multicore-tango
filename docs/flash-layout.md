# Flash layout: what is needed to decide it

**Status 2026-12-22: the layout below is on Multicore-1 and all five machines start and switch from it.** The rescue core is at 0 since 2026-12-23 (`docs/rescue.md`). The Tang's flash is 8 MB (0x800000 = 8192 KB). Sizes below were measured from
the files on the PC unless marked otherwise.

## The layout (on Multicore-1 since 2026-12-22)

| Address | Size | Contents |
|---|---|---|
| 0x000000 | 576 KB | Rescue core |
| 0x090000 | 896 KB | Amiga |
| 0x170000 | 896 KB | Beeb |
| 0x250000 | 896 KB | Master |
| 0x330000 | 896 KB | Electron |
| 0x410000 | 896 KB | Atom (hands over to 0) |
| 0x4F0000 | 896 KB | C64 (later) |
| 0x5D0000 | 544 KB | Acorn ROMs, packed |
| 0x658000 | 32 KB | free |
| 0x660000 | 128 KB | C64 ROMs (later): four 1541 DOS versions at most |
| 0x680000 | 512 KB | Kickstart 3.1 |
| 0x700000 | 256 KB | Kickstart 1.3, once (where it is now) |
| 0x740000 | 256 KB | free |
| 0x780000 | 512 KB | Kickstart 2.04 (where it is now) |

Free: 288 KB. Everything starts on a 64 KB boundary. Kickstart 1.3 and 2.04 stay where the Amiga core reads them now; Kickstart 3.1 moves to 0x680000. That address was chosen
for the Amiga core: any new one costs it 160 to 390 cells (0x5D0000: 311 too many), but this one differs from 0x480000 in one address bit that the other two Kickstarts have as well, so the core
keeps 0x480000 inside and that wire is fixed to 1 (`--kick-ones 0x200000`): 20528 of 20736, fewer than `u8-uc`.
**Built 2026-12-22** (`python tools/make_image.py u9-one` -> `fpga/out/new-layout/flash.bin`, md5 26145639...): a stand-in at 0 that only hands over to the Amiga (`python fpga/rescue/measure.py pass`),
Amiga `build_amiga.sh u9-one --next 0x170000 --id-byte --kick13-once clear --define UART_FIFO_BSRAM --kick31 0x480000 --kick-ones 0x200000`, the Acorns with `build_acorn.sh`. Timing: Acorns met; the
Amiga has the daily core's audio hold (-0.13 ns, daily -0.25) and HDMI reset warnings (-1.08, the same). Order: Amiga, Beeb, Master, Electron, Atom, back to the Amiga.
Undo on Multicore-1: `fpga/out/five-machines/got.bin` is its whole flash as read back from the test layout.

Proven on the board: cores start from these 64 KB boundaries, and a core without block RAM at 0 hands over. The rescue core works there too (2026-12-23). Not proven yet: a C64 core on this shield.

**Acorn ROMs, packed from 1024 to 544 KB:** hoglet67's loader clears the 256 KB of memory first, and has a table that says where each 16 KB block goes, so empty blocks needn't be stored: only its
address, length and table (constants in each core's `mem_tang_20k.vhd`) change. The length must be one less than the real one: the loader stops a byte late, and that byte lands in another ROM. (Today
it spoils the first byte of the Atom's bank 0, SDDOS, which the Atom therefore doesn't see; the packed image keeps that byte.) `fpga/acorn/sim/rom_layout.py` makes the packed image and runs the
cores' own loader in a simulator (WSL, 52 s): all four get the same memory as today. No core reads 0x5A0000-0x5C0000, but for that one byte. The Beeb and the Master each read only their own 256 KB.

**C64:** the public core for this board (github.com/vossstef/tang_nano_20k_c64) keeps up to four 1541 DOS versions in the flash, 0x200000-0x21FFFF in its own layout: 128 KB with all, 16 KB with the
standard one; its KERNAL comes from the SD card. From its documents only: not tried.

## The earlier test layout (2026-12-22, replaced)

All five machines start from it and switch both ways. It has no room for a C64 or the rescue core.

| Address | Contents | Next core |
|---|---|---|
| 0x000000 | Amiga (`u8-uc`) | 0x100000 |
| 0x100000 | Beeb | 0x200000 |
| 0x200000 | Master | 0x300000 |
| 0x300000 | Electron | 0x600000 |
| 0x400000 | Kickstart 3.1, old copy, unused | |
| 0x480000 | Kickstart 3.1 | |
| 0x500000 | Acorn ROMs (1 MB, hoglet67's release 11) | |
| 0x600000 | Atom | 0 |
| 0x700000 | Kickstart 1.3 (twice; the core reads the first) | |
| 0x780000 | Kickstart 2.04 | |

`fpga/acorn/build_acorn.sh` has these next addresses built in (`NEXT=<hex>` for another).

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
3. ~~Start addresses~~: 64 KB boundaries work (Multicore-1, all five).
4. ~~Does the Amiga core fit with a hand-over?~~ **Yes, on paper (2026-12-22), together with 5 and 6;** see below. Runs and switches on Multicore-1.
5. ~~Kickstart 3.1 at a new address~~: a build option (`--kick31`).
6. ~~Kickstart 1.3 stored once~~: a build option (`--kick13-once mask`).
7. ~~Acorn ROMs~~: packed to 544 KB, above; not on a board yet.
8. **C64 core:** which core, does it run on this shield, and how much flash do its ROMs (BASIC, KERNAL, characters, 1541) take beside the bitstream?
9. **Clock chip:** the Acorn cores need the MS5351 programmed (135 and 24.576 MHz); it was off under NanoMig. ~~Does NanoMig run with it on?~~ Yes, on Multicore-1, where the Acorn values are saved.
10. **Flash chip:** JEDEC ID 0B 40 17 on Multicore-1 (8 MB; 0B should be XTX). Still to find in its datasheet: erase block size and block lock (for protecting the rescue core).

Nothing here blocks the layout any more; 8 matters when the C64 starts.

## The Amiga core with a hand-over, built 2026-12-22

`fpga/nanomig/build_amiga.sh` patches and builds a copy of amiga-tango's v0.22 + RTC core (about 3 minutes; several can run at once). Unpatched it gives
the core on the Amigas bit for bit. The Pico sets value `G` to 0xA5 and the FPGA loads the next core (`handover.v`; "M" is the stereo mix on an Amiga); the
status reply's fifth byte becomes 0xB0 for "Amiga".

| Build | Logic (of 20736) | |
|---|---|---|
| unchanged | 20460 | |
| hand-over written into NanoMig's `sysctrl.v` | about 100 LUTs too many | the edit made Gowin rearrange unrelated logic: 300 more |
| hand-over in a module of its own, without the identity byte | 35 too many | |
| the same with the identity byte | 20642 | fits |
| and Kickstart 3.1 at 0x480000 | 20639 | fits |
| and Kickstart 1.3 once (`mask`) | 20543 | fits, but can't load the next core on the board (below) |
| **with the flash chip reset, `clear`, UART_FIFO_BSRAM (`u8-uc`)** | **20566** | **fits; switches on the board** |

- The core is full, and a change of one line moves the result by a few hundred LUTs either way: a build that doesn't fit is worth rewording before anything is taken out.
  A new Kickstart address means a new build that has to fit again.
- Timing: setup is met everywhere. Gowin reports small hold (-0.10 ns) and recovery (-1.07 ns) violations on audio and HDMI reset signals; the core in daily use has the same
  ones (-0.25 and -1.08).
- Leaving MIDI out saves nothing: Gowin already removes it.
- `handover_tb.v` (iverilog): nothing but that exact message triggers it.

- **The flash chip's read mode:** NanoMig leaves the chip in "continuous read", where it ignores commands, and the FPGA can't load the next core (no picture until a power cycle). `handover.v`
  resets NanoMig's flash reader at the right moment first; `run_tests.sh` checks it against a model of the chip at 60 clock phases.
- Finding a build that fits: `syn` stops after synthesis and counts the cells; up to 17462 fitted, 17501 and more didn't. `opt_goal=area` and `map_option=2` gain nothing.
  Real room: NanoMig's switch UART_FIFO_BSRAM moves buffers from logic into 2 of the 10 free memory blocks; DENISE_BITPLANE_EBR would take the other 8 (20375 with both).

- **PPP is in this core** (`ENABLE_AT_MODEM`, part of v0.22; menu "Serial: PPP"; amiga-tango's old `ppp` build option isn't needed). **It must stay:** Workbench's TCP/IP and adding or updating
  WHDLoad games use it (user, 2026-12-22). UART_FIFO_BSRAM changes the buffers PPP goes through; `run_tests.sh` finds no difference from the ones in logic, and on Multicore-1 the link, ping and an 880 KB download (full size) work with it (2026-12-22).

Build used: `build_amiga.sh u8-uc --next 0x100000 --id-byte --kick31 0x480000 --kick13-once clear --define UART_FIFO_BSRAM`

## Fixed already

- All four Acorns, the Amiga, the C64 and all three Kickstarts stay (user).
- Another core doesn't take over the rescue core's job, and updates never write to the rescue core (user).
- Layout changes start with a backup of the whole 8 MB.
