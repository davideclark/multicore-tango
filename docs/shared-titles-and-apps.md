# One title list on the card, for every launcher (Android first)

**Status 2026-12-24: steps 1 and 2 are done (`docs/card-format-acorn.md`; the list is on Multicore-1's card). Step 3, the Android app: first version 0.1 builds, not run on a phone yet; see "The new Android app". The sections "What exists" and "Proposed" describe the time before.**

## What the user decided (2026-12-24)

- **The SD card is the master copy of all titles, all machines. No launcher may depend on the PC's web launcher.** So everything a launcher needs to show and start a title goes onto the card.
- Launchers to come, all using it: web (exists), **Android (now)**, iPhone (later, on the MacBook), the capacitive screen and the 10" tablet screen (later).
  Now only Android, and what the web launcher needs changed to support it.
- **A new, separate Android app**, so that the old one stays as a fallback.
- **Keep the app as it works now** ("I like the way the app works at the moment, don't change things too much as it will make the iOS port trickier").
- **Acorn first**, then the C64.
- **The phone must be able to do everything the web launcher does**: it is an alternative to it. So also Acorn notes, controls, tested, machine choice, descriptions, pictures, Add disk; C64 Add game, Remove, pictures; and the update button.
- **Favourites and tested are shared** by all launchers (on the card, not per device).
- Two launchers changing the same title: as on the Amiga, the second is told that it changed, loads it again and tries again.

## What exists (checked in the code 2026-12-24)

**Amiga: already on the card.** `Launcher/library/` (design and format: amiga-tango's `docs/master-title-list-design-2026-12-07.md`, "As built"): `version.txt`, `changes.log`, `next.txt`, `<section>/<letter>.txt` with lines
`<entry> TAB <rev> TAB <JSON>`, `media/`, `packs/`, `incoming/`. **Only the Pico writes it**, by the `lib` commands (`pico/FPGA-Companion/src/lib.c`; its header lists them); clients read by FTP. A change names the rev it was
made from; `ERROR: CHANGED <rev>` if the title moved on. Favourites: `Launcher/favorites.txt` by the Pico's `fav` (`favs.c`), shared already (the app falls back to its own list only with old firmware).
This format must stay readable by the old launchers.

**Acorn: only the disks are on the card.** The rest is on the PC:

| What | Where now |
|---|---|
| The titles: 1,216 Beeb, 603 Electron, 1,105 Atom, 172 others, 629 disks (the last list repeats the disks of the others) | made at each start from `multi_disk_image.img` by `launcher/acorn/library.py` (D.GAMES on disk 0, GAMDATA on 811/513/511, the Atom archive) |
| Disks added by the user | `launcher/acorn/added.json` |
| Notes, controls, descriptions, tested | `launcher/acorn/notes.json`, `controls.json`, `descriptions.json`, `tested.json` (in git) |
| Favourites, chosen machine | `launcher/data/acorn/prefs.json` |
| Pictures: 986 files, 18 MB, for 1,383 titles; Wikipedia texts for 300 | acorn-tango's `web/media/`; own ones `launcher/data/acorn/pictures` |
| Instructions | read from the disk images when asked (`instructions.py`) |

A title there is named by text (`beeb/ZALAGA|A1-R1`, `atom/890`, `more/disk360`), not by a number.

**C64:** the games are files in the card's `C64/`; the pictures are on the card too since 2026-12-24 (`docs/card-format-c64.md`). No favourites, notes or tested yet.

**The Android app** (amiga-tango's `android/`, 1.0, `f76b697`; about 8,000 lines of Kotlin, Compose): Amiga only. Bluetooth first, then WiFi (`link/PicoConnector.kt`); keeps a copy of the title list on the phone (`sync/LibrarySync.kt`).
It doesn't ask which machine runs, and a system's page fetches from the card as soon as it opens (`SystemHomeScreen.kt`): **an Acorn restarts each time. Don't open the old app on Multicore-1 while an Acorn runs.**

- An unchanged copy is in this repo's `android/`, **not committed**. It compiles. Tests: 100, of which 9 skipped and **8 failed**: `TitleSearchTest` (2) wants `tools/search_cases.json` from amiga-tango; `WhdCheckTest` (6) also fails looking
  something up, probably its test files outside `android/` (not looked into). `assembleDebug` hasn't run, as the tests stopped the build.
- Build: `export JAVA_HOME="$(cygpath -w ~/AppData/Local/Android/jdk-17*)"; ./gradlew testDebugUnitTest assembleDebug` in `android/` (1.5 minutes the first time).
- The new app needs its own `applicationId`, name and icon, so that both can be installed. The release key is outside the repos (`~/RetroNano-signing`).

## Proposed (not yet agreed in detail: step 1 writes it out for the user to read)

- **The Acorn list in the Amiga list's format**: same letter files, versions, records with a rev, pictures in the sizes the screens need. The apps and screens then use the code they have.
- **Needs new Pico firmware:** `lib.c` accepts only the sections `games`, `demos`, `utils`, `workbench`. `fav` takes any `<section of a-z>/<number>` already.
- **Each Acorn title gets a fixed number** like the Amiga's. The text names of today go into the record, so that notes, controls, tested and favourites can be carried over.
- A record holds all that is needed to start the title without the disk image: machine, disk number(s), program, how it starts, PAGE, plus notes, controls, tested, description.
- The web launcher makes the first list and puts it on the card; from then on it is a client like the others, its files on the PC only a cache and backup.

Open questions for step 1:

- Own sections in the same `Launcher/library/`, or a list of its own beside it? The old launchers must not stumble over sections they don't know (app: `TitleList.kt` skips unknown keys in `version.txt`; web, screens and iPhone not checked).
- `fav`'s file holds about 1,300 titles and is shared with the Amiga's.
- Instructions: from the disk on the card, or copied to the card as text?
- Add disk writes `BEEB.MMB` on the card and the PC's copy: the phone has no copy, so the card's must be enough.
- The old launchers' texts that come from others (Wikipedia, pictures) go on the card, never into this public repo.

## The rule for the card while an Acorn runs

**Being changed: see "When an Acorn is running" in `docs/card-format-acorn.md`.** With today's cores every use of the card restarts an Acorn. So all launchers:

- ask `machine` first (it doesn't touch the card), and again before each job;
- fetch lists and pictures while the Amiga or the C64 runs, or as part of Play, which restarts the Acorn anyway;
- warn before saving a note, controls, tested or a favourite while an Acorn runs, as it restarts the game.

## Steps

1. Write the card format down for the user to read. Nothing else until the user has read it.
2. Pico firmware for the new sections; web launcher: put the Acorn data on the card and use it from there. Tried on Multicore-1.
3. Android app: first page (Amiga, Acorn, C64; what runs; update button), machine check, Play switches machine, Acorn pages in the style of the Amiga's.
4. The same for the C64: its data on the card, then its pages in the app.
5. Later: iPhone (MacBook), capacitive screen, 10" screen.

## The new Android app (`android/`, version 0.5, 2026-12-24)

- Its own app beside the old one: id `com.davidclark.multicore`, name Multicore; the Kotlin package is still `com.davidclark.retronano`. The icon is still the old app's.
- **First page** (`ui/MachineScreen.kt`): what runs, Amiga, Acorn, C64 (only starts it so far), and the update button. The Amiga's pages are the old app's; Play changes to the Amiga first, and other
  commands for the Amiga don't go out while another machine runs (`ConnectorShell` in `play/Steps.kt` asks `machine` in the same session).
- **Acorn:** home, sections with letters, favourites and tested filters, search, title page (Play, disk's menu, programs, notes, about, instructions, machine, tested), controls. `play/Board.kt` (what runs, switching),
  `play/AcornPlay.kt` (starting by typing, from the record and `system.json`), `library/AcornChanges.kt` (changes wait on the phone until the card has them; the rules of `launcher/acorn/cardlist.py`).
- **Since 0.2:** pictures (add, change, remove, back to the original) and Add disk (.ssd, .dsd; finishing one that was cut off), straight on the card without the PC: `library/AcornDisk.kt` (the rules of `adddisk.py`, `mmb.py`, `records.py`,
  `instructions.py`), `library/AcornEditor.kt`. `tools/make_disk_cases.py` + `AcornDiskTest`: 207 real disks give the same records and instructions as the web launcher. Both tried on the board (user, 2026-12-24).
- **Since 0.3: the C64's pages** (`library/C64Games.kt`, `C64Library.kt`, `ui/C64Screen.kt`): games with pictures, Play (each form), Add game (also from a zip), Remove (moved to a folder on the card), pictures (0.4: back to the original too), restart. Honey Bee and the controller work from the app (user). The pictures are on the card since then
  (`docs/card-format-c64.md`), for the web launcher too. `C64Test` compares the rules with the web launcher's (`tools/make_c64_cases.py`). Adding and removing on the board: to be tried.
- **Since 0.5:** Test joystick (Acorn page, Machine; to be tried on the board) and an own icon (a joystick, `res/drawable/ic_launcher_fg.xml`).
- The private Acorn logo comes from git-ignored `launcher/data/android-res`; without it the public one is used.
- **Tests:** `AcornTest` compares the typed keys with the web launcher's own code (`acorn_cases.json`) and reads all 3,555 real titles. 107 tests, the same 8 failures as the unchanged copy (files outside `android/` missing).
  `ACORN_HOST=<address> ./gradlew testDebugUnitTest --tests '*AcornLiveTest'` uses a real board over WiFi: first copy of the list 146 s (26.5 MB of pictures), a favourite and "tested" saved in 4 s while the Beeb ran.
  It leaves MEMORY TEST marked as tested on the card. Playing from the app isn't tested on the board yet. On the user's phone (Android 10) since 2026-12-24: list in 35 s, then the picture bundles with files, MB and time left.
  The old app asks for the size of every picture (2,449 on the Amiga side, 0.1 s each) before it fetches the first: minutes of "0 KB of 0 KB" on a first copy; the new one fetches the bundles first.
- **Bluetooth and a copy don't go together (2026-12-24):** while the phone copied picture bundles, nine Bluetooth connects in a row got no answer; telnet answered in 0.1 s (one radio in the Pico). So while this phone copies, commands
  go over WiFi first, and one unanswered connect is enough to try WiFi (`link/PicoConnector.kt`; not yet tried in a Play).
- **The pad lags in a game while the phone copies pictures** (user, 2026-12-24, Zalaga: fine without a copy, a bit laggy with one). The user is happy with that, as it only happens while the phone syncs: no firmware change.
  If it ever matters (the other screens copy too): mapped keys go out from `key_task` in `hid.c` at priority idle + 2, the FTP session runs at `configMAX_PRIORITIES - 3`.
