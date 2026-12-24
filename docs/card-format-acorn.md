# The Acorn title list on the SD card: format

**Status 2026-12-24: agreed with the user (the answers are at the end). Built: card sharing, the Pico's part, the web launcher and the list on Multicore-1's card; the Android app's first version.** Why and what was decided: `docs/shared-titles-and-apps.md`.

The numbers here were measured with the real collection: trial records for every title were made on the PC and compared with the Pico's limits.

## In short

- All Acorn titles go onto the card, in files like those of the Amiga list. Every launcher reads them from there and none needs the PC.
- It is **a list of its own beside the Amiga's**, so nothing changes for the Amiga or for the old launchers.
- Only the Pico writes it. If two launchers change the same title, the second is told, loads it again and tries again, as on the Amiga.
- A title's record holds everything needed to show **and start** it, including the exact text to type. So a fix for one game (as for Cholo or Airlift) is made once and every launcher has it.
- About 1.9 MB of titles and texts, plus pictures (18 MB in their present size, and the smaller sizes made from them).

## Why not inside the Amiga's list

The old launchers read `Launcher/library/version.txt`. The web launcher, the Android app and the iPhone app skip sections they don't know. The two small screens don't: they would fetch every Acorn letter file over Bluetooth (1.9 MB, at
about 5 KB/s), throw it away, and leave their quick way of updating at each Acorn change. A separate list avoids that, and also keeps the two version numbers apart: marking an Acorn game as tested doesn't make an Amiga launcher look for news.

The C64 needs no list: its files are the list (`docs/card-format-c64.md`).

## Files

```
Launcher/acorn/
  version.txt              "<version>", then "<section>/<L> <version>" lines, then "system <version>"
  changes.log              "<version> put|remove <section>/<L> <entry>", only ever added to
  next.txt                 "<section> <next free number>"
  system.json              machines, waiting times, key tables (below)
  favorites.txt            one title per line: "beeb/1209"
  <section>/<L>.txt        titles: "<entry> TAB <rev> TAB <record>"
  media/<section>/<NN>/<entry>/    a title's pictures (NN = entry / 100, two digits)
  packs/<section>/<L>.pack         the phones' pictures of one letter in one file, for the first fetch
  incoming/<file>          what a launcher uploaded for the Pico to take in
```

All as in `Launcher/library/` (amiga-tango's `docs/master-title-list-design-2026-12-07.md`, "As built"). `rev` is the list's version at the title's last change; the Pico sets it.
Nothing outside this folder changes: the games stay in `BEEB.MMB` and `ASA`.

## Sections and numbers

| Section | Titles | Number | Letter file |
|---|---|---|---|
| `beeb` | 1,216 | new, given once | first letter of the title, `0` for the rest |
| `electron` | 603 | new, given once | the same |
| `atom` | 1,105 | the archive's own number (`atom/890` stays) | the same |
| `disks` | 629 | the disk's number in the collection | its hundreds: disk 360 is in `disks/3.txt`; `A` for 1000-1099 and so on |

- That is 91 letter files; the Pico can keep 160 per list. The largest is 108 KB (the Amiga's largest is 205 KB, which takes 1.4 s to change).
- **"Demos, magazines and more" is no section of its own any more.** Today a disk like 360 is there twice, as `more/disk360` and as `disks/disk360`, with separate notes. On the card it is one title with `"more":true`, shown under "Demos, magazines and more". There is no "All disks" list any more; the other `disks` records are only there for the title pages (which files are on the disk) and for Add disk.
- Today's text name goes into the record as `key`, to carry over notes, controls, tested, favourites and pictures.
- Numbers are never used again. The PC keeps the table text name -> number (git-ignored, backed up to the NAS), so that a list made for another board gets the same numbers.

## A title's record

One line of compact JSON, at most 32 KB (largest in the trial: 6.6 KB). Shown here over several lines:

```json
{"title":"Zalaga","entry":1209,"section":"beeb","folder":"Z","key":"beeb/ZALAGA|A1-R1",
 "publisher":"Aardvark","profile":"beeb","machine":"master","disk":27,
 "start":{"type":["OS.\"DIN 0 27\":OS.\"DIN 2 28\":PA.=&1900:CH.\":0.$.ZALAGA\""]},
 "notes":"...","controls":{"1":{"left":"1d","cross":"28"}},"tested":"2026-12-21",
 "about":"...","wiki":{"text":"...","title":"...","url":"..."},"instructions":"...",
 "media":{...}}
```

| Field | Meaning |
|---|---|
| `title`, `entry`, `section`, `folder` | needed by the Pico; `folder` is the letter file |
| `key` | today's text name |
| `publisher`, `genre`, `collections` | as today (the last two: Atom only) |
| `profile` | the machine it is made for: `beeb`, `master`, `electron`, `atom` |
| `machine` | the machine the user chose; left out when it is `profile`. Same two names as on the Amiga |
| `disk` | its disk's number; none for the Atom |
| `start` | how to start it, see below |
| `start_electron` | the same for the Electron, only where it differs (999 titles and disks) |
| `notes` | the user's notes, up to 2,000 characters |
| `controls` | per player ("1", "2"): pad input -> key code or joystick action, as in today's `controls.json` |
| `tested` | the day it was marked; left out when not tested |
| `about` | the user's own description. Deleting it brings `wiki` back |
| `wiki` | the Wikipedia text with its page's title and address (300 titles) |
| `instructions` | the text found on the disk (295 titles, 449 KB together) |
| `added` | file name and day, for a disk added by the user |

A launcher that changes a record keeps every field it doesn't know, so that a newer launcher's data survives an older one.

### Start

```json
"start":{"type":["<line>", "<line>"],"shift":true}
```

1. Switch to the machine if another one runs, and bring it to a fresh BASIC prompt.
2. Type each line, with Return.
3. With `"shift":true`: Shift+Break afterwards (the disk starts itself).
4. Send the title's `controls` to the Pico: `padmap clear`, then one `padmap set` for each.

The lines are those the web launcher types today, with all its special cases already in them. The longest is 126 characters.

### Disks

A `disks` record also has what the title page shows, so that no launcher reads disk images:

```json
{"title":"...","entry":360,"section":"disks","folder":"3","more":true,"profile":"beeb","name":"...",
 "second":361,"opt":3,"insert":"OS.\"DIN 0 360\":OS.\"DIN 2 361\"","drive":0,"files":[["$.!BOOT",25,6400,6400,0], ...], "start":{...}}
```

- `name`: the disk's name in the collection. `first` or `second`: the disk's other side. `opt`: its start option.
- `files`: name, size, load address, start address, 1 for BASIC. A sixth item is a ready line to type where the usual rule doesn't work (Airlift).
- `insert`: what puts the disk in, ready to type, with its special cases (Cholo). `drive`: 0, or 2 for a second side.
- To start a file picked from the list, the launcher types `insert`, a colon, and then for BASIC `PA.=&<page>:CH.":<drive>.<name>"` (page: the load address in hex if it is a multiple of 256 from E00 to 7000, else 1900), otherwise
  `OS."RUN :<drive>.<name>"`. A sixth item is typed as it is. Only files that are BASIC or start from 100 up to below 8000 (hex) are offered. The rule is `file_line()` in `launcher/acorn/records.py`; `make_list --check` compares it for all 16,211 files. It also goes into a file of test cases for the apps.
- `"adding":true`: being written, or cut off; not shown. Any launcher can finish it: if the disk is whole on the card its records are made, else its slot is given back.
- Titles sharing the disk: all with the same `disk`, found in the launcher's copy of the list.

## Pictures

The Acorn pictures are screenshots, nearly all 640 pixels wide, WebP, 116 KB at most: 986 pictures for 1,383 titles.

```json
"media":{"shot":"media/beeb/12/1209/shot.webp","phone":"packs/beeb/Z.pack",
         "screen":["shot-s.jpg","shot-l.jpg","icon-s.565","icon-l.565"],"stamp":"..."}
```

- Same file names, sizes and `stamp` as in the Amiga list, so the apps and screens can use the code they have. `stamp` changes with the picture, which tells a launcher to fetch it again.
- A picture used by several titles is stored with each of them.
- A picture set later gets its phone size as a file (`phone_files`), not in the bundle.
- **Back to the first picture**: when a user's picture first replaces the original, the original stays beside it as `first.webp` and `"first":true` is set. Any launcher can then go back to it, not only the one that changed it (on the Amiga only that one can).
- "No picture" is `"media":{"none":true}`.

## `system.json`

```json
{"format":1,"profiles":["beeb","master","electron","atom"],
 "machines":{"beeb":{"name":"BBC Micro","boot":2.5,"line":0.3,"reset":"full","copro_off":true,"keys":{"A":[4,0]}}}}
```

Per machine: seconds until the prompt is there, the pause after a line, how to reset it, and which key gives which character. The web launcher has these in its program today; here, every launcher gets the same values and a correction reaches
all of them. With the key tables it is about 3.5 KB (limit 8 KB).

## Pico commands

Built 2026-12-24 (`lib.c`, `favs.c`; `pico/tests/lib_test/run_tests.py` runs them on the PC, with the Amiga's old tests), in firmware `multi24`; on Multicore-1 since 2026-12-24.

The commands of the Amiga list with the list's name in front; replies unchanged. Without the name they mean the Amiga list, as now.

```
lib acorn version | changes <since> | newentry <section>
lib acorn get <section>/<entry> <L>
lib acorn put <section>/<entry> <L>|- <rev> <file>
lib acorn remove <section>/<entry> <L> <rev>
lib acorn system <file> <rev>
lib acorn read <file> <offset> <count>      lib acorn write <file> <offset> <base64>
fav acorn                                   fav acorn add|remove <section>/<entry>
```

- `ERROR: CHANGED <rev>`: changed elsewhere since. `ERROR: EXISTS <rev>`: that number is taken.
- Favourites have a file of their own: the Amiga's holds about 1,300 titles and old launchers don't see entries they can't show.
- At power-on the Pico finishes or drops a change that a power cut interrupted, in each list.
- A Pico with older firmware gives no `OK`: the launcher then says that the Pico needs an update.

## Reading the list

As on the Amiga: `version.txt` first; then `system.json` and the letter files whose version changed; then new pictures; the launcher's own copy of `version.txt` last, so that a fetch that was cut off is done again. Each launcher keeps a copy and shows it at once, also without the board.

## When an Acorn is running

Until now a running Acorn restarted each time the Pico used the card. That was how the cores were built, not a limit of the hardware (the user asked, 2026-12-24). The card bridge has been changed so that the Pico and the Acorn take turns, one
512-byte block at a time (`fpga/acorn/acorn_sdc.vhd`). **It passes in the simulator, and the Pico's side (`multi23`) passes its tests on the PC; neither has run on a board yet.** What each Acorn does with the card, from the sources:

| Machine | Writes | Waits for a block | So the Pico may |
|---|---|---|---|
| Beeb, Master, Electron (MMFS) | only inside `BEEB.MMB`; it only reads the card's folders | without limit | read everything, write everything but `BEEB.MMB`, while a game runs |
| Atom (AtoMMC) | creates and changes files itself, and keeps parts of the card's file tables in memory | about 0.1 s | read while a program runs; **a write still restarts the Atom**, or a later save on the Atom could damage the card |

- So on the Beeb, Master and Electron notes, controls, "tested" and favourites are saved while the game runs, and lists and pictures load meanwhile.
- **On the Atom** a change waits in the launcher, marked "not saved yet", until the next Play, another machine, or "Save now (restarts the Atom)". Controls go to the Pico at once and can be tried.
- Writing into `BEEB.MMB` (Add disk) restarts any Acorn: MMFS keeps a disk's catalogue in memory.
- With an older Acorn core every use of the card still restarts it. The Pico finds out by itself which kind it has: a core that shares answers 5A in the third byte of the card's status (`machine` then says "card shared while it runs").
- On the Atom only file and folder downloads over FTP and reading the title list and favourites go on beside the program; any other card command still restarts it. Deleting, renaming or replacing `BEEB.MMB` itself also restarts the others.
- Not looked at: ADFS on the Master (its partition isn't on this card). The MMFS source read is today's, the ROMs in the cores are older.

## Add disk, without the PC

Today the PC's copy of the collection is compared with the card. From now on the card alone counts:

1. Read the catalogue of `BEEB.MMB` on the card (8 KB for each 511 disks) and choose a slot that is free there **and** has no record in `disks`. Free now: 159 for the Beeb, 234 for the Electron.
2. `lib acorn put disks/<n> - 0` with `"adding":true`. If another launcher is taking the same slot, the Pico answers `EXISTS`: choose the next one.
3. Write the disk into the slot, read it back and compare; then its catalogue entry. `BEEB.MMB` keeps its size and place.
4. Put the finished record, and a title in `beeb` or `electron`.

If this is interrupted, the record with `adding` remains: it isn't shown as a title, and Add disk offers to finish or clear it. The launcher must read the disk's catalogue itself (names, sizes, start option), about as much work as the web launcher's `mmb.py`.

## Making the first list

**Made and checked on the PC, and on Multicore-1's card since 2026-12-24 (the card is the master now, don't make it again):** `python -m launcher.acorn.make_list` (16 s) -> git-ignored `launcher/data/acorn/card`; `--check` compares every title with what the web launcher does; `pico/tests/lib_test/real_list.py` runs the Pico's own list code on it. 3,555 titles, 1,383 pictures, 191 MB in 7,065 files (the texts 2.2 MB, largest letter file 122 KB, `system.json` 3.8 KB). The title numbers are in `launcher/data/acorn/numbers.json`: keep it.

- The web launcher makes it once from the collection, the notes, controls, tested, favourites, chosen machines, texts and pictures on the PC, and copies it to the card while the Amiga runs. Every file is compared after copying. `version.txt` is written last, so a launcher never sees half a list.
- After that the web launcher is a launcher like the others. Its files on the PC are only a copy; it also keeps a backup of the list, because the card then holds the only master.
- `notes.json`, `controls.json` and `tested.json` stay in git as they are now and are no longer updated.
- **Never in this public repo:** the list itself, Wikipedia texts, instructions, pictures.
- A list belongs to its collection. All Acorn boards have the same one so far; another board's added disks need their own records.

## Not in this format

Instructions are taken from the disks once, when the list is made or a disk is added. Removing a disk from `BEEB.MMB` isn't offered today and stays that way.

## The user's answers (2026-12-24)

1. Saving while a game runs: to do, by sharing the card (above).
2. "Demos, magazines and more" stays. **"All disks" goes**: the Amiga side has no such list either.
3. Instructions and Wikipedia texts: they must go on the card.
4. Going back to the original picture from any launcher: yes.
5. The PC's copy of the collection needn't match any more: the card is the master.
6. Pictures for the small screens now: yes.
