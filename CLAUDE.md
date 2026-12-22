# multicore-tango

One system in which a board (Tang Nano 20K on the dual-DB9 shield, Pico 2 W running FPGA-Companion) can run an Amiga or an
Acorn, and later a C64: one Pico firmware, one flash image, one launcher.

Read "Current state" first. Keep "Current state" and "To do" up to date (replace, don't append) at each milestone.

## The three repos

- `../amiga-tango`: the NanoMig Amiga core, in use on several Amiga boards. **Don't change it or its boards.** It has no CLAUDE.md:
  read its `HANDOFF.md` and `docs/mac-build-and-flash.md`. Its FPGA-Companion fork is a separate git repo in the untracked `src/FPGA-Companion`, branch `local/ble`.
- `../acorn-tango`: hoglet67's Acorn cores with our bridge. Read its `CLAUDE.md`, `docs/design.md` section 8 and `docs/usb-stick-updates.md`.
- Both stay as they are, and each keeps building its own cores. **This repo owns** the merged Pico firmware, the flash layout and
  image tool, and the merged launcher.

## Rules

- **Test board: Acorn-1 only** (Pico Bluetooth `2C:CF:67:EC:50:E2`, BOOTSEL serial `98B507D04D7C9155`). Never use the Amigas' Picos.
- **Identify the board before every flash.** Every Tang reports the same USB serial, so read its core back and check the Pico. One Tang on USB at a time.
- **Power from the PSU or USB, never both** (the shield ties the Pico's USB 5 V to the board's 5 V).
- **Never format Acorn-1's 64 GB SD card:** it holds both Amiga and Acorn files. `BEEB.MMB` must stay in one piece in the card's first 4 GB.
- **ROM, Kickstart and disk images are copyrighted: never commit them**, nor flash images that contain them. This repo is public.
- **Never edit upstream submodules in place.** Patch a copy at build time, or keep patches in this repo.
- **Push to GitHub when a feature is complete.**
- Never load one of the chained cores into RAM on a board whose flash holds other cores in the chain: it could hand over to them.
- Pico firmware: code for one machine runs only when that machine's core is loaded, and telnet/Bluetooth commands keep
  the names and replies the existing launchers use.

## Current state (2026-12-22)

- Repo set up; no code yet. Nothing built or flashed from here.
- Acorn-1 runs acorn-tango's four cores and its Pico firmware `clock1`.
- FPGA-Companion: amiga-tango's `local/ble` is still at `bfcf5d0`, the commit acorn-tango imported, so the two copies haven't
  diverged: acorn-tango's is that plus 20 commits. A trial `git subtree split` in a scratch clone gave exactly that history.
- Flash layout: what is known and what must be measured is in `docs/flash-layout.md`. Not decided.

## To do

1. Merge the FPGA-Companion copies (plan with the user for review).
2. Measure what `docs/flash-layout.md` lists, then fix the 8 MB layout with the user.
3. The Amiga core in the multiboot chain with the Acorn cores, on Acorn-1 (the main risk).
4. Flash image tool.
5. Merged launcher, web first.
6. Later: C64, updates from a USB stick, the other boards.
