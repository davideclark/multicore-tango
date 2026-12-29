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

- **Now:** 791 WHDLoad demos are on `HDD/demos.hdf`; no demo in the list has a `whd` block, so none has Play WHDLoad or slave updates.
- **Record format:** a demo's `whd` is as a game's, plus `site` (`whdload.de/demos/<site>.lha`), `hdd` (its own disks) and `options` (`Q` 3: 5.5 MB). The screen reads these since 2026-12-29.
  **Other launchers ignore `hdd` and would start `games.hdf`: don't put these blocks on a card before Android, the iPhone and the web launchers know them.**
- **Matching:** `tools/match_whd_demos.py` -> `launcher/data/amiga/whd-demos.json` (blocks ready) and `whd-demos-unclear.tsv`. 235 packages surely match a listed demo, 66 are doubtful (mostly megademos that aren't in the list), 490 aren't listed.
- **Updates:** against whdload.de's weekly `WHDIDemos.lzh` of 2026-12-28: 662 the same, 45 differ (19 of them listed; 3 want another data folder, so can't just be replaced), 5 with no slave of that name, 79 not matched to the site.
- **To do:** the user's answers on the doubtful and unlisted ones; update floppies; the check itself (`demos/` lines of `new500.html`); Android; then the records on the card.
