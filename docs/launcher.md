# Multicore launcher: what is decided

**Status 2026-12-22:** the user approved the plan ("no are-you-sure message"). Start it: `python -m launcher` in the repo's folder, http://localhost:8090/. Test: `python -m launcher.test_launcher` (20 s,
against a pretended Pico over WiFi and Bluetooth).

- **Step 1 (landing page, guard, Amiga side): done, tried by the user on Multicore-1:** floppy and WHDLoad games start, the Atom doesn't restart with the Amiga page open, Play switches from the Atom.
- **Step 2 (Acorn side): done, tried by the user on Multicore-1 ("all seems well").** It types over Bluetooth; keys are refused while the Amiga runs.
  Leaving the Amiga, the Pico restarts before its answer to `machine` is out and the link just goes silent: the launcher then waits for the new machine.
- **Atom shows its `>` prompt but takes no keys, from the launcher or a keyboard (2026-12-22): a joystick is being pushed.** The Atom core reads both joysticks as rows of its keyboard, and
  its ROM takes a key only when all others are up. Here a joystick lay on the floor, pushed up. The menu still works, and the Pico answers OK to every key. The Beeb and Electron aren't affected.
- **Step 3 (pictures): built, tested against Multicore-1 as if this PC had none.** `launcher/amiga/pictures.py`: one FTP connection for all, what is on the screen first, again after a failure, only while the
  Amiga runs and no Play is busy; the page asks again until a picture is there. 60 pictures: 15.9 s, all identical; a full page of 24 in about 15 s. Test: `python -m launcher.test_launcher PictureTests`.
- Time of a launch without a machine change: a Bluetooth message and its answer take 88 ms (measured on the Atom), and the Atom and Electron need one per key. Finding the board takes seconds more when
  the link has rested (4 minutes unused, so that a phone can have it): opening a title's page connects already. `launcher/data/acorn/actions.log` has each launch's time.
- **Add title, Edit, Remove, Revert pictures (Amiga): built and tried on Multicore-1's card with a throwaway title (2026-12-22):** the list was the same afterwards. `launcher/amiga/addtitle.py`,
  `titlepics.py`, `manual.py`, `fetch_media.py`; the card's list is the only master. Remove takes the title out first, then deletes its disks unless another title uses them. Needs the Amiga running.
- **Add disk (Acorn): built and tried on Multicore-1's card with the Amiga and with the Beeb running (2026-12-22);** the test disk's slot was put back byte for byte. `launcher/acorn/adddisk.py`.
  The first added disk makes our own copy of the collection, `launcher/data/acorn/multi_disk_image.img` (1.9 GB, git-ignored); acorn-tango's stays as it is. There is no Remove for an Acorn disk.
- The Acorn titles come from acorn-tango's `downloads/sdcard/multi_disk_image.img`, which is what went onto Multicore-1's card. A disk added there later would be in the list but not on this card.
- Acorn notes, controls, descriptions and tested titles: `launcher/acorn/*.json`, in git. The rest of what it writes: `launcher/data/`, not in git.

- **First page (user's wish, 2026-12-24):** big tiles with each system's logo, heading and footer as before. Where the logos come from, and why the Acorn owl is our own drawing: `launcher/logos/README.md`.
- **C64 page (2026-12-24, `launcher/c64/`): done, tried by the user on Multicore-1 ("all seems to be working well"; asked to try cartridge, disk, a switch from another machine, and a `.prg`).** The games are the files in the card's `C64` folder, one row per name; Play takes
  the cartridge if there is one, else the disk, else the program; the other forms have their own button. All over WiFi: the C64, like the Amiga, doesn't mind card accesses. New files on the card show up by themselves.
  **Pictures (2026-12-24, `gamepics.py`), works (user):** one per game, chosen, dropped or pasted on the page, made into a WebP of at most 960 pixels, on the card since later that day (`docs/card-format-c64.md`; a copy of each shown one in `launcher/data/c64/card-pictures`), by the game's name; it stays when the game is removed.
  **Add game and Remove (2026-12-24, `launcher/c64/addgame.py`), tests pass; adding a game from the page works on Multicore-1 and it plays (user); Remove not known to be tried:** a .crt, .d64, .g64, .prg or a zip of them is checked (cartridge types from the core's `cartridge.sv`), copied as `C64/adding.tmp`, read back and renamed;
  the card's rename refuses an existing name, so nothing is overwritten. Remove takes the game out of the drive, copies its files to `launcher/data/c64/removed` and deletes them. If an Acorn runs, both switch to the C64 first (user's wish).
  A command now names the machines it is for (`board.command(..., on=)`), and the Acorn side types only while an Acorn runs, no longer whenever it isn't the Amiga.

## The user's design (2026-12-22)

- A new launcher for multicore boards. The launchers of amiga-tango and acorn-tango stay as they are.
- **First page: one button per system**, Amiga and Acorn now; Commodore 64 or Spectrum could follow.
- **Amiga** opens the same page as the existing Amiga launcher's landing page.
- Titles of different systems are not mixed, and there is no search across systems.
- **Play switches the board to the title's machine when needed**, then sets the title up and starts it.

Assumed, as the user hasn't objected: the Acorn button opens the existing Acorn launcher's page, and the launcher lives in this repo, in `launcher/`.

## Plan (2026-12-22)

One Python program in `launcher/`, one address (port 8090; the old launchers use 8081 and 8082):

| Address | What | From |
|---|---|---|
| `/` | landing page: a button per system from one list in the code, and which machine runs now | new |
| `/amiga/` | the existing Amiga launcher's page and functions | copy of amiga-tango's `web/*.py`, `index.html` and the `tools/` modules they import |
| `/acorn/` | the existing Acorn launcher's page and functions | copy of acorn-tango's `web/*.py`, `index.html` |

- **Copies, not imports:** both need changes, and the old repos stay as they are. Both have a `server.py` and a `library.py`, so each copy becomes a package of its own. Note the commits copied from.
- **Data:** pictures (3.8 GB on the Amiga side) are read where they are, in the old repos. What the launcher writes goes into this repo's `launcher/data/` (git-ignored if it isn't ours to publish),
  never into the old repos.
- **One guard for the board (`board.py`), used by both sides:** one job at a time; knows the running machine (`machine`, which doesn't touch the card; asked again before a job, as the menu can switch
  too). Amiga code reaches the card (telnet card commands, FTP) only through it, and it refuses while an Acorn runs. Pages then show their lists and pictures from the PC's copy.
- **Play:** the guard switches to the title's machine if needed, waits until the Pico says it runs (and is back on WiFi for the Amiga), then the old launcher's own Play does the rest.
- **Pictures:** from the PC first; what is missing comes over one shared FTP connection with retries, only while the Amiga runs.
- **Links:** as now, WiFi for the Amiga side, Bluetooth for the Acorn side: both are tested that way. The Acorn side gets Multicore-1's Bluetooth address, never Acorn-1's.

Steps, each tried on Multicore-1 before the next: 1. landing page, guard, Amiga side; 2. Acorn side; 3. pictures. Tests without the board: a pretended Pico that fails the test on any card access while an
Acorn runs.

## What it has to deal with

- **An Acorn restarts at every card access of the Pico** (until the cores and Pico firmware that share the card are on the board, `docs/card-format-acorn.md`)**.** No polling of the board, FTP or picture loading while an Acorn runs. amiga-tango's launcher polls: with it open, the Atom restarted every 5-15 s.
- **Leaving the Amiga stops it at once** (`machine <name>` waits half a second for the last card write), so unsaved work in a program is lost.
- `machine <name>` answers `OK: switching`, then the Pico restarts, so the connection drops; reconnect and check with `machine`. One command of the first test never took effect,
  probably because of a time limit of only 6 s on the Bluetooth call; with 25 s all worked.
- **Pictures:** the Pico takes 3 FTP connections at once and amiga-tango's launcher opens one per picture, so on a new board most stay blank. Use one shared connection, and retry.
  100 games in the list have no picture at all.
- amiga-tango's "added" label on 733 WHDLoad-only games confused the user: leave it out or say "WHDLoad only".
- `run_title.py` (in `tools/`) starts any Acorn title with acorn-tango's launcher code, switching machine first. On the Amiga side, amiga-tango's `web/server.py` sets up floppy and WHDLoad titles.

## The Acorn side uses the list on the card (2026-12-24, built and tested on the PC; the board has no list yet)

- Titles, notes, controls, tested, favourites, chosen machines, texts and pictures come from `Launcher/acorn` on the card (`acorn/cardlist.py`, on top of the Amiga's `cardlib.py`). The PC keeps a copy in `launcher/data/acorn/cache/<board>`. `notes.json`, `controls.json`, `tested.json`, `added.json`, `prefs.json` are only read by `make_list.py`.
- A change shows at once and is saved in the background. What isn't on the card yet is in `pending.json` and in a line on the page: board off, or the Atom runs (saved with the next Play or machine change, or by "Save now").
- Changed on two devices: different fields both stay; for the same field the one saved first stays and the other user is told.
- Add disk needs only the card; one that was cut off can be finished or cleared from its page. "All disks" is gone.
- Needs Pico `multi24` or newer and the list on the card. Tests: `python -m launcher.test_acorn_card` (4 s) and `python -m launcher.test_launcher` (1 min).
- **When the list goes onto the card:** make it again first (`make_list`, after moving the old `launcher/data/acorn/card` away; numbers stay), and move `launcher/data/acorn/cache` away, because both would be version 1.
