# iPhone changes for the Android app to pick up

Written on the Mac, for the PC. Each entry is something the iPhone app now does differently from `android/` on purpose. Newest first.
When Android has it, the PC marks the entry "done in Android <version>". iPhone-only fixes aren't listed.

## 4. A star or note saved with the next Play spoils that Play on the Atom (bug, 2026-12-24) - to do
- **Cause:** while the Atom runs, changes wait and the next Play writes them first (`flush(force = true)`). The Pico then holds the Atom in reset until 4 s after its last use of the card (`keeper_task` in `acorn_disks.c`), but Play goes on at once:
  Break and the start commands are typed into a machine in reset, which then restarts. Only when the same machine stays (Atom to Atom, or an Acorn with an old core); a change of machine isn't affected.
- **iPhone:** after such a save it waits 6 s before typing (`saveFirst` in `Views/AcornJobs.swift`), and doesn't check the list on the card while a job runs (reads after a write prolong the hold).
- **Android:** `saveFirst`'s counterpart in `ui/AcornScreens.kt` (line 127). The web launcher's `start` after `card.flush(force=True)` in `launcher/acorn/server.py` looks the same: to check.
- Found by reading the code and the Pico's trace; not tried on a board yet.

## 3. Opening the C64 page restarts a running Atom (bug, found by the user, 2026-12-24) - to do
- **Cause, in the Pico:** FTP's `CWD` checks the folder with `sdc_lock()` instead of `sdc_lock_read()` (`pico/FPGA-Companion/src/ftpd.c`, the `f_stat` under `"CWD"`), and on the Atom everything but reading holds the machine in reset.
  The other reads (`LIST`, `SIZE`, `RETR`) have the right lock. **Best fixed there**, in the next Pico firmware: that one word.
- **Android has it too:** `FtpCard.list` in `library/C64Games.kt` does `f.cwd("/$folder")`, then `f.list()`, every 15 s while a C64 page is open.
- **iPhone:** lists the folder by name, `LIST /C64`, without `CWD` (`FTPCard.list` in `Library/C64Games.swift`, `list(path)` in `Sync/FTPClient.swift`), so it works with the firmware boards have now. A missing folder answers 550 after the listing instead of before it.

## 1. Title list: the button and the progress in one place (user's request, 2026-12-24) - to do
- **Wanted:** "Check for changes" and the download progress (with Stop) share one "Title list" panel, right under the tiles (Workbench, Games, Demos ...). The panel never moves, so neither do the tiles.
- **Android now (0.6):** the progress panel is above the tiles while copying, the button's panel is below them: `ui/SystemHomeScreen.kt` (`if (sync.isActive) item(key = "progress")` and `if (!sync.isActive) item`),
  and the same pair in `ui/AcornScreens.kt`.
- **To do:** remove the upper panel in both; make the lower one unconditional: `SyncStatus(sync)`, then Stop while `sync.isActive`, else the button with its WiFi hint.
  This replaces "time left above the tiles" in `docs/ios-start.md`.
- While searching, the panel comes after the results, also during a copy.
- On the Acorn page the panel stands between the tiles and the Machine panel.
- iPhone: `Views/SystemHomeView.swift` (`e1530cf`) and `Views/AcornViews.swift`.

## 2. Title list: count only drops in a row (Mac's suggestion, 2026-12-24) - to do, if the user wants it
- **Why:** the first copy to the iPhone (55 bundles, then 2,394 single pictures) had two drops where the Pico gave no answer for 10 s. Android stops after more than 5 drops in the whole copy, however much arrived in between.
- **iPhone:** the count starts again when at least one file arrived since the last drop, so it gives up only when nothing gets through: `arrived` in `Sync/LibrarySync.swift` (`3a7ac41`).
- **Android:** `failures` in `sync/LibrarySync.kt`.
- Not tried in a real copy yet: that copy ran on the build before this change.
