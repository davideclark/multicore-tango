# The touchscreens for a multicore board: 3.5" (`screen/`) and 10" (`screen10/`, below)

`screen/`: firmware for the capacitive screen (Guition JC3248W535, 3.5", 480x320, ESP32-S3). It began as amiga-tango's `esp32/` (37862d8), which stays as it is
for the Amiga boards. Pages and rules follow the Android app. **State (2026-12-29): builds, and its tests pass on the PC; not yet run on a screen or against a board.**

## Pages

- **First page:** the three machines, the system's name (rename), Pads, WiFi, and an update from the stick (second tap to confirm).
- **Amiga:** as before; Play changes to the Amiga first.
- **Acorn:** Beeb, Electron, Atom, demos; the four machines, Break, Reset, Test joystick, Check the list. A title: picture, facts, notes, programs on the disk, Play, machine, Controls, Tested, star.
- **C64:** the games in `/C64`, with their pictures; Play per kind (cartridge, disk, program), Start or Restart.
- **Only in the app and the web launcher**, as they need files, photos or long typing: adding games and disks, own pictures, editing texts.

## Build, test, flash

- `python -m platformio run` in `screen/`: 1.5 minutes the first time, then about 20 s.
- `python screen/test/run.py` (15 s, after one build): the rules against the Android app's cases and the real Acorn list, and the whole firmware against a pretended board. Its pages are then in `screen/.pio/sim/*.png`.
  The pretended board restarts an Atom at a write, holds it in reset for 4 s, and restarts the Pico once more after a change of machine. It has no tasks at the same time, no real timing, touch or radio, and JPEGs are a grey box.
- `python -m platformio run -t upload --upload-port <port>`: the port of the screen meant; a screen belongs to one system (`/launcher/wifi.json` on its card). Not `-t nobuild`.
- A card without `wifi.json` starts the set-up pages; then the lists fill from the board's card (WiFi is quickest).

## The 10" screen (`screen10/`, user's choice to do first, 2026-12-29)

Guition JC8012P4A1C, 1280x800, ESP32-P4, ESP-IDF 6.0.2 and LVGL. It began as amiga-tango's `esp32p4/` (37862d8). **State: builds, tests pass on the PC, on the user's screen since 2026-12-29: moved from Amiga-1 to Multicore-1 with Other system, lists copied, Zalaga plays from it (user). C64, Amiga Play and WHDLoad demos not tried from it yet.** Same pages and rules as the 3.5" one.
- **Shared:** it compiles `screen/src/{rules.h,machines,listfiles,multisync,play}` and `lib/webp`; `main/arduino/` pretends to be Arduino for them, `main/shared.*` ties them to this screen's own link. A change in
  those files needs both screens built and tested. New pages: `main/ui_multi.inl`.
- **Build:** `screen10\idf.ps1 build` (PowerShell). **Flash:** the same with `-p <port> flash`: the old flash is in git-ignored `backups/screen10-80F1B2D5C9A7-before-multicore-2026-12-29-16MB.bin`; check the USB serial (`80:F1:B2:D5:C9:A7`).
- **Test:** `python screen10/test/run.py` (15 s, after one build): the real pages drawn by LVGL on the PC, against the 3.5" screen's pretended board (`screen/test/sim/board.inl`); pages in `screen10/build/sim/*.png`. JPEGs are a
  coloured box there. Not tested by it: panel, touch, radio, JPEG engine, memory, tasks at the same time.
- **Never flash its ESP32-C6** (WiFi and Bluetooth chip) before that chip's flash is backed up. Don't change the display timing without trying it on the panel.
- **Moving it to another system:** first page, tap the name, **Other system**; it restarts and asks which (`main/newsystem.*`). WiFi passwords stay; until the new one is picked it talks to no board, and only over Bluetooth. At
- **Each system keeps its own titles, pictures, favourites and unsent choices** (10", 2026-12-29, as the phone app): the one in use in `/launcher`, the others in `/systems/<Bluetooth address>`; changing over is renaming, at the next start. A system it hasn't had starts from a copy of the current one (no choices, no Acorn pages until the board has them), compared as a whole. Cut off, it goes on at the next start (PC test: a cut at every step). Not yet tried on the screen; the 3.5" one doesn't have it.
  the next start the old system's stars, machine choices and unsaved Acorn changes are put away (`*.old`) and every title is compared. The 3.5" screen doesn't have this button yet.

## How it fits together

- `rules.h`: what the Android app decides, as plain C++. `machines.*`: which machine runs, and a guard on every command, so that none restarts an Acorn or reaches the wrong machine.
- `multisync.*`: the Acorn and C64 lists, pictures and changes waiting to be saved. `play.*`: every start and change of machine. `ui_multi.inl`: the new pages.
- `lib/webp`: libwebp 1.4.0's decoder, unchanged, plus an empty `config.h` (the C64 pictures are WebP).
- The Acorn owl is private: `make_logos.py` puts it in on this PC only; the repo has the public logo.

## WHDLoad demos (started 2026-12-29; user: capacitive screens first, then Android)

- **On Multicore-1's card since 2026-12-29** (read back and compared): 239 demos with a `whd` block, 16 update floppies, 14 older versions out of the list (disk files stay), by `tools/send_whd_demos.py`; backup of the
  list before: git-ignored `backups/multicore1-card-list-2026-12-29`. **Jesus on E's plays (user).** It crashed once (red screen) while the PC copied files to the same card, and again (music on, screen blank) while the 10" screen read lists and pictures. It starts with PRELOAD, so once loaded it should hardly need the card: copying is a weak suspect now. Not known: the slave, or its machine (A1200, 68020; the floppy version has A500 1MB). **Closed (user, 2026-12-29): the same red screen on Amiga-1** (WHDLoad, the original core, nothing copied), and the floppy version crashes there too: not Multicore-1's core nor the copying, but the NanoMig core or the demo. See `docs/core-68000.md`.
  So the tool holds the Amiga in reset while it writes. The other demos and the slave updates haven't been tried on the board.
- **Record format:** a demo's `whd` is as a game's, plus `site` (`whdload.de/demos/<site>.lha`; without it no update check), `hdd` (its own disks) and `options` (`Q` 3: 5.5 MB).
  The screen, Android 0.7 and this repo's web launcher read these and check whdload.de's `demos/` lines (PC tests only). **The iPhone app, older Android versions, the old screens and
  amiga-tango's web launcher ignore `hdd` and would start `games.hdf`, where the demo isn't found.**
- **Matching:** `tools/match_whd_demos.py launcher/data/amiga/whdload-demos-all.html`, with the user's answers in it (`ANSWERS`, `REMOVE`): 239 titles get a WHDLoad version, 550 packages aren't in the list.
- **Prepared by** `tools/prepare_whd_demos.py` -> `launcher/data/amiga/demo-records.json` (239 blocks), 16 update floppies in `card/Launcher/whdupdate/`, `demo-remove.json` (14 older versions to take
  out of the list; their disk files stay). Not offered: 5 newer slaves (another data folder, or versions that can't be compared). Two demos have no `site`.
- **To do:** try a slave update; the iPhone app. The 550 unlisted ones as new titles: the user hasn't decided.
