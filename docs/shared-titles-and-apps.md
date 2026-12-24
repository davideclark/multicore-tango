# One title list on the card, for every launcher (Android first)

**Status 2026-12-24: step 1 is written, `docs/card-format-acorn.md` (it also answers the open questions below, as proposals): the user has read and answered it. First comes sharing the card with a running Acorn: done in the simulator, next the cores and the Pico firmware.**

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

**C64:** the games are files in the card's `C64/`; pictures are on the PC (`launcher/data/c64/pictures`), by the game's name. No favourites, notes or tested yet.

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
