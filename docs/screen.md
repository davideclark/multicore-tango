# The touchscreen for a multicore board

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

## How it fits together

- `rules.h`: what the Android app decides, as plain C++. `machines.*`: which machine runs, and a guard on every command, so that none restarts an Acorn or reaches the wrong machine.
- `multisync.*`: the Acorn and C64 lists, pictures and changes waiting to be saved. `play.*`: every start and change of machine. `ui_multi.inl`: the new pages.
- `lib/webp`: libwebp 1.4.0's decoder, unchanged, plus an empty `config.h` (the C64 pictures are WebP).
- The Acorn owl is private: `make_logos.py` puts it in on this PC only; the repo has the public logo.

## WHDLoad demos (started 2026-12-29; user: capacitive screens first, then Android)

- **Now:** 791 WHDLoad demos are on `HDD/demos.hdf`; no demo in the card's list has a `whd` block yet, so none has Play WHDLoad or slave updates.
- **Record format:** a demo's `whd` is as a game's, plus `site` (`whdload.de/demos/<site>.lha`; without it no update check), `hdd` (its own disks) and `options` (`Q` 3: 5.5 MB).
  The screen, Android 0.7 and this repo's web launcher read these and check whdload.de's `demos/` lines (PC tests only). **The iPhone app, older Android versions, the old screens and
  amiga-tango's web launcher ignore `hdd` and would start `games.hdf`, where the demo isn't found.**
- **Matching:** `tools/match_whd_demos.py launcher/data/amiga/whdload-demos-all.html`, with the user's answers in it (`ANSWERS`, `REMOVE`): 239 titles get a WHDLoad version, 550 packages aren't in the list.
- **Ready for the card:** `tools/prepare_whd_demos.py` -> `launcher/data/amiga/demo-records.json` (239 blocks), 16 update floppies in `card/Launcher/whdupdate/`, `demo-remove.json` (14 older versions to take
  out of the list; their disk files stay). Not offered: 5 newer slaves (another data folder, or versions that can't be compared). Two demos have no `site`.
- **To do:** try it on Multicore-1, starting with one demo (Jesus on E's, entry 1052); then all records and the removals; the iPhone app. The 550 unlisted ones as new titles: the user hasn't decided.
