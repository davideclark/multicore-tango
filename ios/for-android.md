# iPhone changes for the Android app to pick up

Written on the Mac, for the PC. Each entry is something the iPhone app now does differently from `android/` on purpose. Newest first.
When Android has it, the PC marks the entry "done in Android <version>". iPhone-only fixes aren't listed.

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
