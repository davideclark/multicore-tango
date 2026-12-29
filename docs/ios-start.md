# The iPhone app: starting on the Mac (written on the PC, 2026-12-24)

The job: the iPhone version of `android/` (0.5), a new app beside the old RetroNano one. Port what is there, in the same page layout and with the same names; the user likes the app as it is.

**Done: the app is called TangoLauncher and is on TestFlight. Its state, what is still to be tried, and how to release it: `ios/README.md`.**

## Get
- `git clone https://github.com/davideclark/multicore-tango` and `https://github.com/davideclark/amiga-tango` side by side (branch `ble` of amiga-tango). The FPGA submodules aren't needed.
- Read `CLAUDE.md` (rules; the board is Multicore-1 only), `docs/shared-titles-and-apps.md` (decisions; "The new Android app" at the end), `docs/card-format-acorn.md`, `docs/card-format-c64.md`, and amiga-tango's `HANDOFF.md` for the iPhone app's history.
- From the NAS (`\\DS1621plus\Development\multicore-tango`), never into git: `launcher/data/android-res` (the user's own Acorn logo) and `launcher/data/acorn/disk_cases.json` (test cases from the real disks; the test needs the collection's image too and may be left out).

## Start
1. Copy `amiga-tango/ios/RetroNano` to `ios/` here (amiga-tango itself stays unchanged). New bundle id and name ("Multicore"), so both apps can be on the phone. Run `xcodegen`; its tests must pass before anything is changed.
2. See what the new app has that the old one hasn't: `diff -ru --strip-trailing-cr ../amiga-tango/android/app/src android/app/src`. The Swift files have the same names as the Kotlin ones. The old iPhone app is also behind the old Android app in places: `HANDOFF.md`, "iOS not done".
3. In this order, trying each on the board: `play/Board.kt` and `ui/MachineScreen.kt` (first page, what runs, switching, updates) and the check of the machine before every Amiga command (`ConnectorShell` in `play/Steps.kt`); the Acorn list (`library/AcornTitles.kt`,
   `AcornChanges.kt`, sync in `sync/LibrarySync.kt`), its pages and Play; controls; pictures and Add disk (`AcornEditor.kt`, `AcornDisk.kt`); the C64 (`C64*.kt`); Test joystick; the icon (`res/drawable/ic_launcher_fg.xml`).
4. Tests: `android/app/src/test/resources/acorn_cases.json` and `c64_cases.json` come from the web launcher's code; use the same files in Swift.

## Found the hard way on Android
- **WiFi and Bluetooth share one radio in the Pico:** while a copy over FTP runs, Bluetooth connections go unanswered. Then use WiFi (telnet) first, and change to WiFi after one unanswered try (`link/PicoConnector.kt`).
- **The first copy:** picture bundles before single pictures, no asking for thousands of sizes first, and real progress with MB and time left above the tiles. The app must carry on after a break. iOS stops the app when the phone locks: keep it awake, as the old app does.
- After `machine <name>` the Pico restarts, often before its answer is out: no answer isn't a failure; ask `machine` until the new one says it runs (about 15 s).
- A write to the card restarts the Atom always, and the other Acorns only when it goes into `BEEB.MMB`. Reading restarts none of them (`Cores.writeBlock`).
- C64: a disk game is typed with key down, 60 ms, key up, 40 ms. Lists over FTP `LIST` (the Pico's `ls` stops at 128 names).

## Working beside the PC
- **One board:** ask the user before using Multicore-1; the PC may be testing on it. (The hang when changing away from the C64 is fixed: update 28.)
- The Mac changes only `ios/` (and its own notes); the PC changes the rest. Pull before starting, commit often, push. Pico firmware and FPGA cores are made on the PC only.
- **What the iPhone app does differently on purpose, for Android to pick up: `ios/for-android.md`.** The Mac adds an entry with each such change; the PC marks it done.

## To do on the iPhone: WHDLoad demos (2026-12-29)

A demo's `whd` record brings its own `hdd` and `options` (they go before system.json's), and `site` for the update check in whdload.de's `demos/` folder: `docs/screen.md`, "WHDLoad demos". As Android: `Catalog.kt` (`Whd.disks`, `Whd.letters`), `WhdCheck.kt` (`plan`).
