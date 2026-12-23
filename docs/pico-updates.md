# The Pico's own firmware from the USB stick (plan)

**Status 2026-12-23: DONE, all six steps, on Multicore-1.** An update file can hold the Pico's firmware and the machines; a firmware that doesn't work is replaced by the old one by itself. Not tried on the board: a power cut during the trial itself (simulated only), and at what point
of the update the user's power cut fell isn't known. Open: the one-time set-up of another board (`tools/pico_split.py` accepts only Multicore-1's Pico so far). How it went:

Step 1: `multi14` (image version 1.726) runs on Multicore-1, settings kept and saved, and the stick recovered from losses in the middle of a read (100, 70, 200 packets; file right each time). Steps 2 and 3 done the same day: whole flash backed up (`backups/pico-602A305D641C5D8D-2026-12-23-214525.bin`, md5 976e7fe2..., read twice; undo: `python tools/pico_split.py restore <it>`), table and `multi14` in half A written and the whole flash compared. It starts from half A; settings kept and saved (all five machines went round), stick and WiFi work. Not checked: into which half a UF2 copied in BOOTSEL mode goes; until then use `pico_split.py`. Made with `tools/pico_split.py`, `tools/pico_partitions.json`, official picotool 2.3.1 in `toolchain/` (the one built with the SDK crashes and has no USB). Rule: the only working copy is never replaced before the new one has proved itself. BOOTSEL and a PC stay the last way out.
**Step 4, and step 5's three bad firmwares, on Multicore-1 the same day:** a firmware that hangs, one that crashes and one that never confirms itself were each started on trial from half B, and `multi17` in half A came back by itself (20-35 s after the trial began);
nothing else changed. Then `multi18` (`2918ef3`, image 1.732) installed itself from the stick into half B: confirmed, "installed 18", back on the Amiga after about 40 s; from half B all five machines, WiFi, stick and pads answer. Then a power-on from cold with half B in use (fine), and update 19 (the same code,
image 1.733) back into half A with the power switched off by the user during the update: it finished by itself. Update 20 (Pico + another Beeb build) installed both in one go, the Tang's flash compared. Update 21
(Pico 1.735, code `c070ffb` = `multi18`'s, + all five machines): the user pulled the stick out while the Pico was being prepared and again while it was being written: stopped, old firmware still running; started again it ran through (80 s). Still to do: another board's first set-up.
**A UF2 copied to the BOOTSEL drive goes into the half that isn't running** (2026-12-23: with A in use the chip named partition 1, `picotool partition info -m rp2350-arm-s`; `multi20`, image 1.836, copied by hand started from half B, settings and half A as before). No trial that way:
if it doesn't work, copy another one, or `pico_split.py restore`. Only `multi14` or newer (older ones don't find the settings) and with a higher image version (a lower one: not tried). After it, an update file with a lower Pico version, such as update 21, is refused as a whole.

## How
The Pico 2 W's chip has this in its start-up ROM: a table divides the flash into halves A and B; a new firmware goes into the half that isn't running, is started once on trial, and stays only if it says itself that it works
(`rom_explicit_buy()`). If it hangs, crashes or loses power before that, the next start is the old one. The trial has a time limit in the chip (16.7 s by the data sheet as remembered, not looked up again; to be measured).

| From | Size | Now | Then |
|---|---|---|---|
| 0x000000 | 8 KB | firmware, 1.1 MB from here | the table |
| 0x002000 | 1984 KB | free from 0x10D200 | half A |
| 0x1F2000 | 1984 KB | free | half B |
| 0x3E2000 | 104 KB | free | free, e.g. for WiFi settings later |
| 0x3FC000 | 4 KB | our settings (`acorn.c`) | the same |
| 0x3FD000 | 8 KB | Bluetooth pairings (BTstack) | the same |
| 0x3FF000 | 4 KB | kept free by the SDK | the same |

## What has to change first (found by reading the code)
- **Settings and pairings would be read from the wrong place.** Running from a half, the chip shifts the address 0x10000000 to the start of that half; `acorn.c` and the SDK's `btstack_flash_bank.c` read at 0x10000000 + offset. Writing uses real addresses. Both must read
  through the unshifted window (0x1C000000). This works in today's layout as well, so it can go in and be tested first.
- **Each firmware needs a version number in its image**, or a normal start can't tell which half is the newer one.
- **Our own restarts:** the Pico restarts when a core is replaced, which would end a trial as failed. So the trial happens in the rescue core, before any change of machine.

## An update with Pico firmware in it
1. Rescue core, whole file checked, as now. The Pico part comes first, then cores and ROMs.
2. Erase the other half and restart (USB devices are asleep then), write it page by page, compare it, restart into it on trial.
3. The new firmware confirms itself only when: the rescue core runs and the note of the update is in the settings, Bluetooth runs, and it has found the stick and its own checksum in the update file. Then one more restart.
4. It goes on with the cores. If the old firmware comes back and finds the note, it says on the screen that the new one didn't start and that nothing else was changed, and doesn't try again by itself.

A new firmware must work with older cores and every rescue core; the flash commands may be added to, never changed.

**Only a higher image version is accepted.** For a lower one the chip erases the old firmware before the new one is confirmed for good, and a power cut between the two would leave none (found by `pico/tests/test_update.py`, which assumes this
order of the chip's ROM; not looked up). To go back to older code: build it again, `--minor <higher number>`. The number is the count of commits + 100 otherwise.

Code: `rp2040/picohalf.c` (the halves), `update.c` (`install_pico`, `trial`). `version` shows both halves. Broken on purpose for tests: `tools/build_pico.py --fault 1|2|3`. In an update file: part `pico=<firmware.uf2>` of `tools/make_update.py`.

**USB devices fall asleep while the Pico's flash is erased** (found on the board 2026-12-23 with `multi15`, twice: the stick was lost right after the first erase, before anything new was started). Everything stands still for about 45 ms per 4 KB, and after
3 ms without a sign of life a USB device sleeps; the stick answered nothing more, not even a reset, until the Pico restarted. So: erase what isn't empty, restart, and only then read the stick and write page by page (under 1 ms each). Confirming erases too, so
a restart follows it. Saving a setting erases every 16th time (`acorn.c`): `update.c` restarts then as well. This may be why update 2 once stopped with "reading the stick" (2026-12-23), not proven.

`multi16` hangs at `update start` when an unconfirmed firmware is in the other half: what is written must come from memory, never from the flash itself (its wiping zeros were a constant). Fixed in `multi17`.

The settings area is tidied at the start (`acorn_store_tidy()`, since `multi18`), so that saves don't erase later: with `multi17` the whole hub slept after a test because the 16th save had erased; even swapping the stick wasn't noticed until the Pico restarted.

## The steps as planned (all done)
1. Firmware that reads settings and pairings through the unshifted window, with a version number. Today's layout, nothing else changes. With it: `usb fault 100 5000`.
2. **Back up the Pico's whole flash** (4 MB, by picotool in BOOTSEL mode; git-ignored, it holds the pairing keys), and compare a second read.
3. The table and the firmware in half A, once by PC. Check: settings and pairings still there, all machines, WiFi, stick, pad. Undo: write the backup.
   Also find out into which half a UF2 copied in BOOTSEL mode goes, as that stays the last way out.
4. `update` writes the other half: from A to B and back, by command.
5. On purpose: a firmware that hangs at once, one that crashes, one that never confirms, the stick pulled out and the power cut while writing and during the trial. The old firmware must come back every time.
6. The Pico part in `make_update.py` and the update screen.
