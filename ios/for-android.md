# iPhone changes for the Android app to pick up

Written on the Mac, for the PC. Each entry is something the iPhone app now does differently from `android/` on purpose. Newest first.
When Android has it, the PC marks the entry "done in Android <version>". iPhone-only fixes aren't listed.

## 7. A game's saved disk plan that can't start the game (Nigel-1, 2026-12-26; user) - to decide, all launchers
- **Seen:** The Pioneer Plague gave Guru `0000000A.00C01570` at every Play. Its record (games/1591) had `"plan":["test2","test3","test"]`, so Play put the user's own disk `Saved/test2.adf` in DF0 and never the game's.
  "Reset to default" on its disk section fixed it (user). Most likely left from testing, and copied with the card: **Multicore-1's card probably has it too.** Other titles weren't checked.
- **User's idea:** go back to the game's default disks when it is run again; not sure it should always happen.
- **Against always:** a plan may be meant, e.g. the game's disk in DF0 and a disk of one's own in DF1 to save on.
- **Suggested:** keep plans, but when the saved plan has none of the title's own disks in DF0, ask before Play: "DF0 has your disk test2, not the game's" with "Use the game's disks" (as Reset to default) and "Play anyway".
  A name in the plan that is no longer in My disks (here `test3`) could be shown on the same line.
- **Where:** `Play/DrivePlan.swift` and `Views/TitleView.swift`; `play/DrivePlan.kt`; amiga-tango's `web/server.py` `plan_of()`. Nothing is changed yet, on the iPhone either.
- Why it crashes instead of asking for a disk: D below.

## 6. The app's name (user, 2026-12-24) - the user's choice for Android
- On the iPhone it is called **TangoLauncher** since version 1.0: under the icon, on the first page and in App Store Connect. The bundle id is `com.davidclark.tangolauncher` (before 1.0: `com.davidclark.multicore`). Not asked for on Android.

## 5. Play fails right after a change of machine (bug, 2026-12-24) - to do
- **Seen on Nigel-1 (iPhone):** Play Firetrack: "Changing to the BBC Micro", then "The link dropped: the connection has timed out unexpectedly". The machine had changed; no start command was typed. The Pico then said `0 steps`: it had restarted with the Beeb already running.
- **Likely cause (from the code, not proven):** the Pico restarts once more when it notices the new core's cold start (`sysctrl.c`, "FPGA cold boot detected"), after it has already answered `running: beeb`.
- **iPhone:** `switchTo` wants the answer twice, 3 s apart, and Play asks its first question (`set`) again if it gets no answer. Since then Amiga to Beeb with Firetrack worked on Nigel-1 (user, once). **Android:** `switchTo` in `play/Board.kt` and `play` in `play/AcornPlay.kt` go on at the first answer. The web launcher's `_switch` in `launcher/acorn/pico.py` too.
- Also: the reason of a failed action stands in red under "failed" (iPhone `ResultView`), without opening the lines. And the phone stays awake while a Play, a change of machine or a save runs, not only during copies: a phone that slept cut a Play off half-way.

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

## 1. Title list: the button and the progress in one place (user's request, 2026-12-24) - done in Android 0.7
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

# To do later, in the Pico's firmware (for the PC)

## A. Saving a favourite without restarting the Atom (user, 2026-12-24: "we need to find a solution to this but not right now")
- **Now:** a star given while the Atom runs waits on the phone (yellow line "not on the card yet") until the next Play, a change of machine or "Save now", because a write to the card restarts the Atom. Other launchers don't see it until then.
  Notes, the tested mark, controls and the chosen machine wait in the same way.
- **Why:** AtoMMC writes files anywhere on the card and keeps parts of its tables in memory (`rp2040/acorn_disks.c`, the comment above `may_share`). Another place on the card doesn't help: the favourites are outside `BEEB.MMB` already
  (`Launcher/acorn/favorites.txt`), which is why the Beeb, Master and Electron save them while they run.
- **Idea 1, suggested:** the Pico keeps the change itself and writes it when the Atom stops (Play, change of machine), and `fav acorn` answers with it included, so every launcher sees it at once.
  To settle: whether it must survive a power-off (then in the Pico's flash), and that launchers can tell such a firmware from an older one before they stop holding the star back. The same for `lib acorn put` would be more work.
- **Idea 2:** a favourites file of fixed size, its sectors overwritten in place, so that the card's tables never change. Not checked: whether the Atom's core lets the Pico write between its own accesses, and what AtoMMC keeps of the data. A mistake could damage the card.
- The launchers change with it: `Library/AcornChanges.swift`, `library/AcornChanges.kt`, `launcher/acorn/cardlist.py`.

## B. FTP's `CWD` restarts the Atom
- One word in `ftpd.c`: see entry 3 above.

## C. The board stops at a change from the Atom to the C64 (Nigel-1, 2026-12-24; user: document it, don't fix it now)
- **Seen:** an Atom game was running, a C64 cartridge game was started from the iPhone app: blank screen, and the board was gone from the network (no ping, no telnet, for 30 s and more; the rest of the WiFi was fine).
  Nigel-1: Pico `c3eb2e7` (1.875), Tang set up with `c64-awake`.
- **Perhaps the same earlier that evening:** the board was silent for at least 40 s and came back after a power-on. The phone had gone to sleep during a Play; which change of machine it was isn't known, nor whether the user had just switched it off.
- **Coming back:** the user had to switch it off and on twice (what the first time showed isn't noted). Then the Pico went through the whole chain by itself, Atom to C64 included (`6 steps`, main loop after 4.0 s, network and card fine).
- **Beside it:** `c64.ini` on that card, not made by the app, inserts `C64/Iceblox Plus.d64` and the cartridge `C64/Ouchrun Ef.crt` at every start of the C64, so that game starts by itself. No sign that it has to do with the hang.
- **Not known:** the cause. Nothing could be read from the board while it was silent, and the Pico's trace starts afresh at each power-on. Guess: the C64 core didn't load, and without a core the Pico doesn't get as far as WiFi.
- **What the tests covered:** `tools/switch_test.py` (40 changes, none hung, on Multicore-1) goes to the C64 from every machine, the Atom too, but only with an idle machine, never with a game running and not on Nigel-1.
- **To look at:** the same change with an Atom game running, many times; the debug UART (the hang watch prints there) or the flash ID while it hangs.
- **Way out for the user:** power off and on. The launchers can only say that the board doesn't answer.

## D. Starting the Amiga from a blank disk made by the Pico crashes it (found 2026-12-26)
- **Cause (from the code and a copy of Nigel-1's `Saved/test2.adf`):** `disks_new` in `disks.c` writes a boot block with no program but a **right checksum**. Kickstart takes that as bootable and runs the empty block, then whatever is in memory after it: a Guru.
- **To do:** leave the checksum 0, so that Kickstart asks for a disk instead. AmigaDOS shouldn't mind when the disk is used for saving; to try on a board with Kickstart 1.3 and 3.1.
- Disks made before keep the fault unless their boot block is changed too.

## E. A Bluetooth pad is gone after a change of machine (Nigel-1, 2026-12-26; user: look into it at home)
- **Seen:** PS4 pad (`054c:09cc`) paired over Bluetooth. After BBC Micro to Amiga, `bt list` said "no controllers"; later the pad was back without a new pairing.
  The moment it dropped wasn't watched, so the change of machine is the likely cause, not proven. Its battery went from 75% to 55% that afternoon (steps of 10%): not flat.
- **Likely cause (code):** a change of machine restarts the Pico (`mcu_hw_reset()`, `acorn.c`), perhaps more than once, and its Bluetooth with it. Nothing ends the pad's link first.
- **Against it:** after a single restart of the Pico the pad once came back by itself in about 1 s (amiga-tango, `docs/ps4-controller-bluetooth-2026-11-04.md`). Perhaps the change takes too long and the pad gives up and switches off.
- **To measure first:** `bt list` and the light bar over a `reboot`, then over each change of machine: how long the Pico's Bluetooth is away, how many restarts, when the pad goes off.
- **Ideas:** Bluetooth up sooner after a restart, or fewer restarts; the Pico calling the pad itself while it is still on. A pad that is off can't be woken from the board, so at the least the launchers could say "Press PS on the controller" after a change.
- **Until then:** press PS once the new machine's picture is there, or play on the USB cable.

## F. An Amiga core that older TVs accept: try the CTA-861 patch on the Amiga 500 core (Multicore-1, 2027-01-01; user wants it tried, on the best-suited core)
- **Seen on a friend's TV (fairly old Panasonic, model not noted, board connected directly).** A laptop on the same lead and socket gave a good picture.

  | Core | Pixel clock | TV |
  |---|---|---|
  | Amiga, PAL + Standard and NTSC + Standard (before: PAL + Wide, no picture) | about 28.4 MHz | no signal |
  | C64 | 31.5 MHz | no signal |
  | Beeb, HDMI mode | 27 MHz | "576p" detected, snow, drops to blank |
  | Master, HDMI mode | 27 MHz | snow, random dots, blank; **steady after the HDMI plug was taken out and put back, twice**, with sound; Galaforce plays |
  | Master, Beeb, Atom, started in DVI mode | 27 MHz | blank, also after a replug |

- **Upstream has the same:** https://github.com/MiSTle-Dev/NanoMig/issues/149 (Panasonic 4K TV, Tang Nano 20K). Measured there: that TV takes up to about 281 Mbps per pair; the Amiga core sends about 285. Better HDMI packets alone
  didn't help, the lower pixel clock did. Its `v17` (line buffer, genlock in the vertical blanking) worked on the reporter's TV and monitor, not through an AV receiver. AI-made, not merged, not fully standard.
  For the C64: https://github.com/MiSTle-Dev/C64Nano/issues/230, our `--cta861`.
- **Why the Amiga 500 core:** `v17` needs 4 memory blocks (reporter's figure, 68000 build); `a5-h` uses 25 of 46 and 81% of the logic. The normal core is 99% full.
- **To do:** read the patch before using it (made for upstream `eddb11c`; ours is v0.22 + our changes), apply it to a build copy, keep Standard and our hand-over; build as a new variant. `v17` also changes the chipset clock to 28.125 MHz:
  check the speed, sound and SDRAM timing. Try it on Multicore-1 with the usual screen first, then on an older TV. Don't use the bitstreams from the issue: unknown source, other Kickstart addresses, pins not compared.
- **First trial, 2027-01-01, on that TV: picture!** Kickstart 1.3's screen, flickering very slightly (user); the cause isn't known. Built on the Mac with open tools (OSS CAD Suite 2027-01-01, `tcl-tk`, about 4 min) from
  https://github.com/freand76/NanoMig (branch `adapt_for_yosys_nextpnr`, `6406e2b`), `v17`'s timing and line buffer carried over by hand; loaded into the Tang's RAM only. The Pico knows the core, card and disks mount.
  Files on the Mac only, not in git: `fpga/out/a500-tv27-test` (`changes.patch`, `nanomig.fs`). Always Kickstart 1.3, no hand-over, not our `a5-h`. Not tried: games, sound, NTSC, other screens.
  The flicker may come from these tools: their author reports dropouts with the normal core too (NanoMig issue 259). So next: the same change in `a5-h` with Gowin on the PC.
- **Test 4, same day: steady, the judder is gone (user).** The first three builds kept step with the Amiga by making 17 of 25 frames one clock longer (46 or 47 extra clocks); a clip of the third showed the picture jumping for
  single frames and back. Moving that clock before vsync (test 2) and sending mode number 17 (test 3) didn't help. Test 4 makes every frame the same (47 extra clocks) and leaves out one blanking line every 2728 frames (55 s).
  So **never vary the frame length from frame to frame**. Files: `test4.patch`, `test4-same-frames.fs` in the same folder.
  Open: after replugging HDMI the picture is torn (upper and lower part at different heights) for about 30 s, then right by itself. The core doesn't notice a replug, so this is probably the TV, put right by the next left-out line (not proved).
  Simulated with the real `video_analyzer`: 626-line PAL is right; 624-line frames lack 2.3 clocks a frame and would drift; uneven line or frame lengths restart the picture in every frame. Interlace, NTSC, games and sound: not tried.
- **Test 5, same day: Battle Squadron (floppy, Kickstart 1.3) plays without trouble, sound fine, no blackouts (user).** With test 4 the TV went black and found the signal again every 52-57 s (user's times), which is its left-out line (55.1 s).
  Test 5 never leaves out a line: frames get 47 extra clocks for 1700 frames, then 46 for 800, so the length changes by one clock twice in 50 s and the drifts cancel in the line buffer. **The code and how to use it: `amiga-tv27/README.md`.**
  (Replaced by test 12, below.) Small faults left: at the start a white screen with two lines near the bottom until the title screen comes; on interlaced screens one clock a frame too many
  (`quota` in `hdmi.sv`: 625-line frames have 48 blanking lines, so the second extra clock must start at `idx + 48`). Not tried: interlace, NTSC, other games, other TVs and monitors, replugging with test 5.
- **Test 12, 2027-01-02: games start right too (user).** SWIV (twice, and a full game), Battle Squadron and Xenon 2 came up without the white screen or the shifted picture of tests 5 to 11; one short black flicker at SWIV's first start.
  It sends a standard 576p frame (864 x 625, mode number 17), makes the Amiga's clock from the HDMI clock (28.421 MHz), and keeps the Amiga's frames even when a game writes the beam position. Tests 6 to 11 changed one part each and weren't enough.
  The fault was the TV locking on in the wrong place after the picture restarts, which still happens 2 or 3 times at a game's start, but not while SWIV is played (counter in the picture).
  **This is the timing to carry over to `a5-h` and the normal Amiga core on the PC; code, details and open points: `amiga-tv27/README.md`.** The apps start normal floppy titles on it (since test 9); no WHDLoad or other machines tried or expected.
- **Take "Overscan" out of the Amiga's Screen menu (user, 2027-01-02) - to do, with the next core build.** It sends 768 dots a line, which isn't a standard 576p width: on that TV test 12 went to no picture with it (`W=1`), and Standard (`W=0`)
  brought it back. The menu is in the core: upstream's `src/misc/amiga.xml`, list `W`, "Overscan", value 1. Patch the build copy; keep Wide at value 2, as saved settings hold the number. Also treat a saved or sent `W=1` as Standard in the
  core (`screen_width` in `hdmi.sv`), or a board that has Overscan saved stays without a picture. Cost: some demos that draw into the border lose a little at the sides.
- **Acorn cores on such a TV: HDMI mode, and replug the HDMI plug once the machine runs.** Not DVI mode. Not tried: Beeb and Atom in HDMI mode with a replug; why it needs the replug isn't known.
- **The menu's Video (HDMI/DVI, `H`) acts only when the core is loaded:** upstream's `bbc_micro_tang20k.vhd` reads the jumper once, at `config_reset_n`. So `set H 1` on a running machine changes nothing on the screen (the
  Master kept its sound with `H=1`); `save quiet` and a change of machine or power-on do. The menu's `action="reset"` probably isn't enough either (not tried). To do: say so in the menu, or make the core follow it at once.
  DVI mode sends 540 lines instead of 576, perhaps why this TV stays blank.
- **Upstream on 2027-01-01:** both are open issues with patches attached; no pull request found for either. Upstream's PR 15 has a DVI build option for the Amiga (`DVI_OUTPUT`), which doesn't lower the clock.
