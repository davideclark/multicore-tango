# TangoLauncher, the iPhone app: state and how to release it (2026-12-24)

The port of `android/` 0.6 to the iPhone; how it was started: `docs/ios-start.md`. Differences from Android and the to-dos for the PC: `for-android.md`.

## Names
- App: **TangoLauncher**, bundle id `com.davidclark.tangolauncher` (fixed now: a build is uploaded). Before 1.0 it was "Multicore", `com.davidclark.multicore`: to iOS another app, with its own data.
- The Xcode project, the target, the test scheme and the Swift module are still called RetroNano.

## A new version for TestFlight
1. If needed raise `MARKETING_VERSION` in `RetroNano/project.yml`. Run the tests (scheme RetroNano), commit: the build number is the number of commits.
2. `ios/testflight.sh` makes the archive (with the public Acorn logo, not the user's own) and uploads nothing.
3. `open -a Xcode "<the path it prints>"`: a running Xcode may not list a new archive by itself.
4. Organizer: Distribute App, TestFlight Internal Only (such a build can't go to outside testers or the App Store). Then the build has to be in the testers' group, on the TestFlight tab in App Store Connect.
- A build stops working 90 days after its upload. **1.0 (822)** was uploaded on 2026-12-24.
- Xcode made the App Store Connect entry itself; the website's New App form offered no bundle id. Xcode took the app's name from the build, with no way to change it there: so `PRODUCT_NAME` is TangoLauncher.

## Tried on a board (Nigel-1 and Multicore-1, by the user, with the development builds)
- Works: finding a board; copying the Amiga's and Acorn's lists and pictures; Amiga games (WHDLoad); Firetrack on the Beeb; a star while a Beeb game runs; Amiga to Beeb and back with a Play; on the Atom a star waits, as meant.
- **Not known to work yet:** the release build on a phone; starting a C64 game (cartridge, disk); the C64 page while an Atom game runs (fixed, not tried again); the wait after a star saved with the next Play on the Atom; an Amiga game again after a power-on;
  everything that writes files to the card: pictures, C64 Add and Remove game, Acorn Add disk.
- Known fault, not the app's as far as known: from an Atom game to the C64 the board stopped (`for-android.md`, C). Power off and on.
