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

- **Test board: Multicore-1 only** (was Amiga-3; the user's choice, 2026-12-22): Pico Bluetooth `2C:CF:67:EC:51:B0`, BOOTSEL serial
  `602A305D641C5D8D`. Check the serial before every UF2.
- **Amiga-1 and Acorn-1 are references: flash nothing on them and don't use their Picos for tests.** Files may be copied from
  their SD cards. To rule them out: Amiga-1's Pico is `88:A2:9E:5B:A9:F7`; Acorn-1's is `2C:CF:67:EC:50:E2`, BOOTSEL serial `98B507D04D7C9155`.
- **Nigel-1** (set up 2026-12-24 as a copy of Multicore-1: Tang flash `fpga/out/c64-awake/flash.bin`, clock chip, Pico `multi24`, card copied from it): Pico's BOOTSEL serial `3B2896E975B14EE4`. It is a finished system for somebody else: no tests on it. How a board is set up: `docs/new-board.md`.
- **Identify the board before every flash.** Every Tang reports the same USB serial, so read its core back and check the Pico
  (a Bluetooth tool may reach another board's Pico first: check `name`). One Tang on USB at a time.
- **Power from the PSU or USB, never both** (the shield ties the Pico's USB 5 V to the board's 5 V).
- **Never format an SD card of these boards.** Multicore-1's 64 GB card holds Amiga files and the Acorn ones beside them, as Acorn-1's
  already has. `BEEB.MMB` must lie in one piece in the card's first 4 GB: a plain copy doesn't guarantee that, use
  `tools/place_beeb.py` (without `--move` it only shows the place).
- **ROM, Kickstart and disk images are copyrighted: never commit them**, nor flash images that contain them. This repo is public.
- **Never edit upstream submodules in place.** Patch a copy at build time, or keep patches in this repo.
- **Push to GitHub when a feature is complete.**
- **No FPGA core changes or rebuilds until the Android app is finished** (user, 2026-12-24), unless the user asks. The C64's hand-over fix was the exception (done, 2026-12-24).
- Never load one of the chained cores into RAM on a board whose flash holds other cores in the chain: it could hand over to them.
- Pico firmware: code for one machine runs only when that machine's core is loaded, and telnet/Bluetooth commands keep
  the names and replies the existing launchers use.

## Build

- Pico 2 W: `python tools/build_pico.py --board pico2 --name <suffix>` -> `firmware/multicore_PICO2W+<suffix>.uf2` (about a minute the first time). Commit first: the
  version string is `git describe`. After a fresh clone: `git submodule update --init -j 4`; the SDK and BTstack are fetched into `toolchain/`.

## Current state (2026-12-30)

- **AMIGA 500 (exact 68000, FX68K) on Multicore-1 since 2026-12-30, in the Electron's place (0x330000): `docs/core-68000.md`.** Update 29 (core `a5-h` + Pico `multi25`), then update 31 (Pico `multi26`, 1.950 in half B). Whole flash should be
  `fpga/out/a500-trial/flash.bin` (md5 e5e9a489..., not yet checked with `flash_check.py`). Undo: update 30 (Electron back; its titles are still on the card). `machine a500` or the menu's Machine page. Jesus on E's runs through, credits too (user);
  on the normal core it crashes at 18:30. Its settings are in `a500.ini` (saved: OCS, Kickstart 1.3, 512K+512K, 2 drives). Kickstart 3.1 here is the A1200's and needs a 68020: blank screen on this core.
  `multi27` (`5c1dcee`, built, on no board): those settings as defaults; put it in the next update. Switching test 2026-12-30: 10 changes away from it (amiga, beeb, master, atom, c64, twice each) and back, none hung, 19-29 s each.

- **Amiga core that can hand over to the next core: builds and fits (2026-12-22); starts on Multicore-1.** `fpga/nanomig/build_amiga.sh` (WSL, Gowin 1.9.12.04), with
  Kickstart 3.1 movable and 1.3 stored once; in use: `u9-one`; details and the fitting tricks in `docs/flash-layout.md`. `multi3` knows its hand-over command (`G` = 0xA5) and identity byte (0xB0).
- **SWITCHING WORKS BOTH WAYS on Multicore-1 (2026-12-22): Amiga -> Atom -> Amiga -> Atom with `machine atom` / `machine amiga`;** after a power-on the board goes to the saved machine
  through the Amiga by itself (user saw the Atom). Clock chip set to the Acorn values and saved (`tools/bl616_console.py COM7 pll_clk`; before: all off at 27 MHz). Undo: the backup below.
- **Amiga <-> Acorn without a power cycle works (2026-12-22, Multicore-1, Atom):** the SD card and drives are there after every switch. `fpga/acorn/`: our Acorn bridge always drives
  the card in SD mode (one data line; the Atom's and Electron's mouse port has the other pins) and pretends to be an SPI card to the core. acorn-tango's own cores put the card in
  SPI mode, which only a power cycle ends (`sd status 20`, no drives on the Amiga): don't use them in a chain with the Amiga.
  `build_acorn.sh <core>` (WSL, several at once) patches a copy of acorn-tango's `fpga` at `d537568` -> `fpga/out/acorn-<core>.bin`; `sim/run.sh` tests it with each core's timing (24 s).
  Built, timing met: Atom 66% logic, Beeb 80% (CLS 93%), Master 69%, Electron 37%. Only the Atom has run on a board; Galaxian loads from the card and plays there (user, 2026-12-22). `tools/run_title.py <title> [machine]` starts any Acorn title over Bluetooth.
- **Multicore-1's card (label AMIGA3) has the Acorn files since 2026-12-22:** `BEEB.MMB` in one piece at cluster 79277 (2.4 GB in), `ASA`, `MENU`, `LIB`, `MANPAGES`, from acorn-tango's
  `multi_disk_image.img`; all compared after the move. `tools/place_beeb.py E <label> [--move]` (administrator) moved 227 .adf files (Games/B, Games/C) up the card for it; copies in git-ignored
  `backups/multicore1-card-moved-adfs`. chkdsk reports duplicate short names (`~2.PAC`) in `Launcher/library/packs`: not from this work, left alone.
- **ALL FIVE MACHINES are in Multicore-1's Tang in the new layout (2026-12-22), each with the card:** `machine beeb|master|electron|atom|amiga` went round once, all five steps, by the Pico's answers; Amiga floppy, WHDLoad and
  Workbench work in it (user). Flash then = `fpga/out/sdram-fix/flash.bin` (md5 4a4e6122...): stand-in 0 (now the rescue core), Amiga `u9-one` 0x90000,
  Beeb 0x170000, Master 0x250000, Electron 0x330000, Atom 0x410000, packed Acorn ROMs 0x5D0000, Kickstarts 3.1 0x680000, 1.3 0x700000, 2.04 0x780000. Undo: `fpga/out/new-layout/flash.bin` (same, with the faulty Beeb core), `fpga/out/five-machines/got.bin` (the layout before).
  After writing, the board can't be read back (all ff) and the Pico doesn't know the core: power-cycle it first, then `reset hold` and read.
- **Acorn cores: the SDRAM's wires (found and fixed 2026-12-22).** The first Beeb core of this layout damaged memory (letters lost bit 6: red and blue text, "Bad program" in Alien 8) though its
  build reported 0 violations: upstream has no timing constraints for the memory chip's pins, and the slowest wires sat at the limit. `fpga/acorn/patch_sdram.py` (always applied by `build_acorn.sh`) sends
  write data a clock earlier, stores read data at the pins and puts the pins in the timing check. **After every Acorn build run `python fpga/acorn/sdram_report.py <core>`; starting and reading the card don't
  show such a fault, then `python tools/acorn_memtest.py <core>` on the board (result on the screen).** `sim/sdram.sh` simulates it. On the board, ROM and RAM without errors (user, 2026-12-22): Beeb 200
  rounds, Alien 8 and Zalaga play; Master (rounds not noted); Electron 89 rounds seen; Atom 200. The tool itself was put together from those tests afterwards and hasn't run on a board yet.
- **Use the loader (openFPGALoader) from an Acorn core, not from the Amiga (found 2026-12-23):** `machine atom`, wait, then read or write. The Amiga core leaves the flash chip in a fast read mode where it takes
  no commands: `Jedec ID : ff`, and the first 256 KB of a read are junk (one page repeated). From the Atom it was `0b` and right each time. Never write after an `ff`: read 64 KB somewhere first.
- **The rescue core (`docs/rescue.md`) is at address 0 of Multicore-1 since 2026-12-23** and every power-on goes through it (dark screen, then the saved machine); the Atom hands over to it. **Whole flash now = `fpga/out/rescue-rescue/flash.bin`**
  (md5 359aaec6..., checked by its checksums; all five machines went round after it). Undo: `fpga/out/sdram-fix/flash.bin`. `rescue start` / `rescue end`; `python tools/flash_check.py <image>` compares the whole flash in 9 s: the
  best check there is, after `rescue start`. It refuses its own area; an unused block erases, writes and reads right (64 KB: 0.4 s). In it the Pico has no card, so its `name` is "(none)".
- **Work on the Tang with both machines in it:** the loader's restart follows the chain, so it may land on the next core. Before every loader call `reset hold` on the Amiga (it restarts the machine).
  Stuck with no picture and flash ID ff: power on with the Pico's BOOTSEL held (Tang's cable only), which leaves the core at 0 running, then write.
- An Acorn restarts at every card access of the Pico: don't leave amiga-tango's web launcher (or its open page) running against this board while an Acorn runs (it polls: a reset every 5-15 s).
- **Multicore-1 before that (checked 2026-12-22):** Tang with NanoMig v0.22+rtc (md5 ce26e329...) and Kickstarts 3.1, 1.3 (twice) and 2.04, all identical to
  amiga-tango's files. Whole flash backed up: git-ignored `backups/multicore1-was-amiga3-flash-8MB-2026-12-22.bin` (md5 137b2406..., the same as
  Acorn-1's backup from when it was Amiga-4). Pico: `ble2b64` (`73f3cc9`), renamed from Amiga-3. 64 GB Amiga card with title list 3694, no Acorn files. The clock chip has presumably not been set for the Acorn cores.
- Old firmware's card times over Bluetooth, to compare: `ls /Games/P` 0.12-0.13 s, `ls /Games/S` 0.13-0.16 s.
- Tools: `tools/pico_cmd.py <command> ...` (Bluetooth, this board only). Reading or writing the Tang: `toolchain/openfpgaloader/bin/openFPGALoader.exe`
  with WinLibs' `mingw64/bin` on the PATH; the whole 8 MB reads in 41 s.
- **amiga-tango's web launcher works with Multicore-1:** in `../amiga-tango/web`: `python server.py --pico multicore-1.local --port 8081 --system multicore-1` (it adds
  data there under `web/systems/multicore-1` and `web/cache/multicore-1`, no code). It opens an FTP connection per picture and the Pico takes 3 at once, so on a new board most
  pictures stayed blank until all 7,680 were copied into its cache from `sd-staging/steve-list-2026-12-16`. The merged launcher should fetch
  them over one shared connection and retry. 100 games have no picture in the list at all (Malta Storm).
- Acorn-1 runs acorn-tango's four cores and its Pico firmware `clock1`.
- **Merged Pico firmware, built but not run on a board yet:** `pico/FPGA-Companion` = amiga-tango's `local/ble` at `bfcf5d0` + acorn-tango's
  20 commits (its `d537568`), imported with full history by `git subtree add` from a `git subtree split` made in a scratch clone. The two copies had not
  diverged. Unchanged, it builds to the same firmware as Acorn-1's `clock1` (only version text, build time and the addresses they shift differ).
  - `multi1` (`811c830`, `firmware/multicore_PICO2W+multi1.uf2`, md5 052cdde5...) adds one change: `acorn_remember_core()` asks once which
    core runs, where `sdc.c` asked the FPGA for every SD card sector, on the Amiga too.
  - **`multi1` runs on Multicore-1's Pico with the Amiga core (2026-12-22):** core recognised, card listings as fast as on `ble2b64`, 0.12 s for the settle step.
    User: Pinball Dreams with the wired PS4 pad and the USB mouse work. The pad's Options button didn't open the menu: most likely this card's `config.ini` has no
    `[MENU] GAMEPAD_TRIGGER=7` (not read; Steve's rebuilt card had the same).
  - `multi2` (`8061ebc`, md5 7867a670...): Options opens the menu on every machine without that line. On Multicore-1's Pico since 2026-12-22; Options works (user).
  - WiFi on `multi2` (2026-12-22): on the user's network as `multicore-1.local` (192.168.1.225 then); FTP download of an 880 KB floppy 3.4-3.7 s (about 250 KB/s, 3 runs
    identical; amiga-tango's notes say 100-200), 15 of 15 pings. The phone app's first sync (2,449 items) completed. Alien Breed plays from floppy and as WHDLoad (user);
    its disks were still set after the Pico's restart.
  - `multi3` (`98165de`, md5 b973cabc...), on Multicore-1's Pico since 2026-12-22: `machine amiga` is a fifth machine; if the saved machine isn't in the flash the
    board stays on the core it started with. With an Amiga core that can't switch it gives the old error reply.
  - `multi20` (`393d319`, md5 1c4a6a2f..., the same code as `multi18`), on Multicore-1's Pico since 2026-12-23: image 1.836 in half B (in use), 1.735 (`multi19`, from update 21) in half A; the higher image version starts (`docs/pico-updates.md`). `version` shows both.
    New firmware: from the stick (tried first, goes back by itself), or a UF2 copied to the BOOTSEL drive: it goes into the half not in use, without a trial; `multi14` or newer, higher image version (commits + 100, or `--minor`). **Update 21 holds the Pico's firmware and all
    five machines**; Tang's flash = `fpga/out/rescue-sticktest/flash.bin`. The next update file needs `multi20` or newer in it, or no Pico part.
    Whole-flash backups: `backups/pico-602A305D641C5D8D-*.bin`.
  - `multi13` (`36ab32a`, md5 2c0465cc...), on Multicore-1's Pico since 2026-12-23: one button starts an update, in the on-screen menu and on the launcher's first page, both used (user); the installed number is shown. A lost read of the stick is
    repeated (`docs/updates.md`, end). Release 2 is installed: **whole flash now `fpga/out/rescue-sticktest/flash.bin`**, with the memory-tested Beeb core.
  - `multi9` (`fed1f3c`, md5 16066761...), on Multicore-1's Pico since 2026-12-23: the user's wording on the update screen. Release 2 (all five machines, only the Beeb differed) with the stick pulled out while the Beeb core was being
    written: stopped, went on when it was back, started the Beeb; flash checked: `fpga/out/rescue-sticktest/flash.bin` again, so the tested Beeb core. Then release 1 again with the
    power switched off while writing: finished by itself. Flash then: `fpga/out/update-1/flash.bin`.
  - `multi8` (`cd56c51`, md5 2b0ca7d2...), on Multicore-1's Pico since 2026-12-23: `update` and `update start <release>` (`docs/updates.md`). Release 1 (the Beeb core as another build, `acorn-beeb-s2p1`) was installed
    from the stick: flash right, machine starts. Whole flash then: `fpga/out/update-1/flash.bin`.
  - `multi7` (`16db12c`, md5 c08bb93e...), on Multicore-1's Pico since 2026-12-23: `usb` (what is on a FAT32 stick in the hat's socket), `usb read <file>` (474 KB/s, checksums right, 8 MB in 17 s), and in the rescue core
    `usb write <address> <file>` into the empty areas only (a core of 907 KB: 7.6 s with erasing and comparing). Sticks are only read. Stock Pico-PIO-USB gives 60 KB/s (one packet per ms): `tools/patches/pio-usb-bulk.patch`.
  - `multi5` (`8b5894b`, md5 168e69f3...), on Multicore-1's Pico since 2026-12-23: the commands `rescue` and `flash`, and the rescue core as a stop in the chain. Amiga and Atom switch as before.
  - `multi4` (md5 ae787b2b...), on Multicore-1's Pico since 2026-12-22: the menu has a Machine page with all five machines, on the Amiga too (`acorn_menu_add()` in `acorn.c`; no core
    rebuilt). User: swapping between the machines from the menu works; expects little use of it, as a machine usually needs more set up than that (disk, title). So leave the page as it is:
    the launcher should switch machine and set up the title in one go.
  - Known limits: `acorn_status_settle()` adds at least 0.1 s to an Amiga start (to measure).
  - Later fixes from the old repos: `git subtree pull --prefix=pico/FPGA-Companion` from `local/ble`, or from a new split of acorn-tango.
- **SIX MACHINES on Multicore-1 since 2026-12-24: the C64 is in, by update 22 from the stick** (Pico since update 23: `multi22` = `b274f17`, image 1.851 in half B, 1.848 in half A: `eject 1` takes the C64's cartridge out; Atom with the new next address; C64 `def1-hdmi0`; its drive ROMs). **Whole flash now =
  `fpga/out/c64-six/flash.bin`** (md5 5f560e73..., checked with `flash_check.py`). Chain: rescue, Amiga, Beeb, Master, Electron, Atom, C64, rescue. User: switching to the C64 and back from the menu, start screen, keyboard, BASIC, `LOAD"$",8`
  without a disk. Update files with C64 or Acorn ROMs are named `-private`: only for people with a ROM licence. Undo: `fpga/out/rescue-sticktest/flash.bin`.
- **Gowin 1.9.12.04 joins the input ports of a VHDL entity that have a default value into one net** (C64, 2026-12-24: processor without wait and interrupts; `docs/c64.md`). Never give input ports defaults; the Acorn bridge and the Amiga's
  `bram.vhd` have some and work, but their netlists haven't been checked for it.
- **Flash layout: `docs/flash-layout.md`;** room for a C64 with its ROMs, and 288 KB free.

## To do

0. **Now (2026-12-30):** (a) (done: switching test) compare the whole flash with `tools/flash_check.py`;
   (b) the launchers learn the machine "Amiga 500" ("cores" in system.json, `docs/core-68000.md`): Android 0.9 works with it (user); web launcher and both screens done and tested on the PC, to try on the board; the 10" screen must be flashed first: until then its PLAY uses the normal core. A1200 titles go to the normal core; (c) exchange slot: cores on the SD card, the Electron's slot as cache; the rescue core
   must learn to read the card, and goes on each board once by cable (updates refuse its area), Multicore-1 first; no wiring changes (user); (d) later Spectrum Next and PET. New core builds need the user's yes.
   From the 10" screen still to try (user): a C64 game, "Update slave" on Desert Dream, "Other system" to Amiga-1 and back; then push to GitHub (many commits not pushed).

1. At each milestone: `python tools/backup_nas.py` copies what isn't in git, and the repo as a bundle, to `\\DS1621plus\Development\multicore-tango` and compares every file (user's choice of place;
   last run 2026-12-22: 625 files). The Acorn collection `multi_disk_image.img` is there too, copied by hand (`acorn-collection`).
2. (done: games tried on all six machines. User, 2026-12-24: Elite, its Tube and its Master version, and Alphatron on the Electron work; `tools/run_title.py <title> [machine]` starts a title.)
   PPP on the new Amiga core works (user, 2026-12-22): ping, and an 880 KB download from the card with `wget` arrived with its full size (speed and contents not checked).
   PPP must stay in every Amiga core (Workbench TCP/IP, WHDLoad updates).
3. Updates from a USB stick (acorn-tango's `docs/usb-stick-updates.md`, section 13; its steps 1, 3 and 4 are done): its step 2 is done too (2026-12-23): the stick reads right through the hub beside keyboard, mouse and PS4 pad (450 KB/s,
   controls fine: user), and pulled out half-way it gives an error at once and is found again when put back. The update file, its tool and the Pico's side work (`docs/updates.md`), also after a
   power cut. Starting one from the on-screen menu and the launcher works. The Pico's own firmware comes from the stick too since 2026-12-23 (`docs/pico-updates.md`, all tested on the board: bad firmware, power cut, stick out). The C64's area (0x4F0000) holds 907 KB of random test data since then: image `fpga/out/rescue-sticktest/flash.bin`.
4. (done: see 1)
5. (done: `tools/make_image.py`)
6. Multicore launcher, web first: the user's design is in `docs/launcher.md`. The plan and what is built are there too: `launcher/`: landing page, Amiga side and Acorn side work (user), pictures load over one connection, and the buttons that change the card (Add title, Edit, Remove, Revert pictures, Add disk) work on it; the user added a game from the page and says all works (2026-12-22). Not known to be tried: fetching a manual with Add title.
   **Next (user, 2026-12-24): a new Android app for all machines, Acorn first, with the SD card as the master copy of all titles and nothing depending on the PC. Decisions, facts and steps: `docs/shared-titles-and-apps.md`. The card format is agreed: `docs/card-format-acorn.md`.** First step: the Pico uses the card while an Acorn runs: bridge `acorn_sdc.vhd` (simulated), Pico `multi23` (`b7b79a5`, stops an Acorn only for writes into BEEB.MMB, on the Atom for all but reading, or with an old core; `pico/tests/test_card.py`), four cores built as variant `sh2` (Atom with `NEXT=004F0000`), timing met, SDRAM report 0 violations. **Update 24 is on Multicore-1 (2026-12-24): whole flash = `fpga/out/six-share/flash.bin`** (md5 9bd0fd0b..., checked), Pico 1.867 in half A. Trial with `tools/share_test.py` (copies over FTP while a game runs): Beeb (Zalaga played, user) and Master (Elite loads, user) go on, all copies identical. Electron (Alphatron) too; the Atom goes on while the Pico only reads and restarts for a write, as planned (user). Memory test on the new cores: all four 200 passes each, 0 errors (user). **The test is a disk on the card now: MEMORY TEST, disk 6** (`tools/make_memtest_disk.py`; Beeb, Master, Electron; started from the launcher; the Atom still by `tools/acorn_memtest.py atom`). **The hang when changing away from the C64 is fixed (2026-12-24): update 28 is on Multicore-1, whole flash = `fpga/out/c64-awake/flash.bin`** (md5 0e73c0d0..., checked), C64 `aw56p3` (`place3 --hold 56`); `tools/switch_test.py 40`: 40 changes, none hung (updates 26 and 27 hung at the 1st and 11th). Cause and the dropped tries: `docs/c64.md`, end. A new C64 core needs that test again: 20 changes are too few. If a start of an update hangs on the way, power off and on: it goes on by itself. Still to test: **saving in a game while the Pico copies** (e.g. Elite's commander; user: later).
   **The first Acorn list is on Multicore-1's card since 2026-12-24** (7,065 files, all compared; `python -m launcher.acorn.make_list`, `tools/copy_acorn_list.py`: the card is the master from now on, don't make it again; numbers in `launcher/data/acorn/numbers.json`: keep). Pico `multi24` (`c3eb2e7`, 1.875 in half B: `lib acorn`, `fav acorn`) by update 25; the Tang's flash is unchanged. The web launcher's Acorn side reads and changes the card's list (`launcher/acorn/cardlist.py`; tested on the PC with a pretended card, `docs/launcher.md`, end; to try on the board). Next: the new app.
   **Touchscreens for multicore boards: `docs/screen.md`.** 10" (`screen10/`, first: user, 2026-12-29) and 3.5" (`screen/`) build and pass their PC tests. The 10" one runs with Multicore-1 since 2026-12-29 (Zalaga plays from it: user; C64 and Amiga to try); the 3.5" one hasn't been flashed (ask first) and lacks the "Other system" button.
   WHDLoad demos (Play, slave updates) are on Multicore-1's card (239 demos; Jesus on E's plays: user). That demo crashes before its credits, on Amiga-1 too: the NanoMig core or the demo, not our build (`docs/screen.md`).
   Android 0.8 (on the phone since 2026-12-29) and the web launcher bring the demos' WHDLoad details themselves (`tools/make_demo_whd.py`), for a system with demos.hdf whose list lacks them (Amiga-1; its card is unchanged). Since 0.7: name a system, controllers' charging state and live list, WiFi and Controllers on the first page, title list in one place. Still open from `ios/for-android.md`: 2 to 5 and 7.
   **The new app is in `android/` (0.6: Acorn pages with own pictures and Add disk, tried on the board (user), and the C64's pages (Play, controller and pictures work, user; Add and Remove game not known to be tried); C64 pictures are on the card now, `docs/card-format-c64.md`; 2026-12-24; on the user's phone, Zalaga starts from it): `docs/shared-titles-and-apps.md`, end.** Test joystick and an own icon are in it too (0.5). It has a button for everything the web pages offer. **The iPhone app is made on the MacBook, in `ios/`: `docs/ios-start.md`** (the Mac changes only that folder). Don't open the old app on Multicore-1 while an Acorn runs: it restarts it.
   The C64 page has Play, Add game, Remove and pictures (user: add, play and pictures work); any machine may be running, as it switches to the C64 itself.
7. **C64: sixth machine; disks, cartridges, controller and sound work (user, 2026-12-24; `docs/c64.md`, "Games").** The drive stays on CBM DOS (user's choice; Dolphin DOS doesn't work in our core). Its page in the launcher works (user; `docs/launcher.md`).
   Add game works too (user, 2026-12-24).
   Next: pictures for it; C64 Dreams v0.60 (24 GB) is left for later (user); a long run or memory test. If this ever becomes a product: consider signed update files (user, 2026-12-23; now checksums only).
   Later: the other boards (one guided set-up).
8. Idea (user, 2026-12-22): RTG for the Amiga core, only if logic is freed first: the core is 99% full, and Gowin's `map_option=2` and `opt_goal=area` free
   nothing (map_option=2 only shows pairs of cells as LUT5s). Memory size (8 MB in all) and speed are the other limits.
