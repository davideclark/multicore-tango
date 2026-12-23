# Updates from a USB stick

**Status 2026-12-23: works on Multicore-1.** Installed from a stick: several undisturbed, one with the stick pulled out and one with the power switched off (user) while a core was being written; the flash was right each time. On the PC (`pico/tests/test_update.py`): bad files refused;
power cut, stick out and faults at every step end in a complete update or an untouched flash. Starting one from the menu and from the launcher's first page is built; from the menu it works on the board (`multi11`, user), from the launcher too (it stopped once and finished at the next power-on, see the end; flash compared). Not done: updating the Pico itself. The idea and the reasons are in acorn-tango's `docs/usb-stick-updates.md`; this is what is built, and it differs where noted.

- One file, `*.tup`, in the top folder of a FAT32 stick; only one such file on the stick, so there is never a choice to get wrong.
- One button (user): a stick with an update is read when it is plugged in. The menu shows its text and the last line of the menu's first page becomes "Start update 2"; the launcher's first page shows the same.
  The Pico remembers the number installed last, so a stick left in isn't offered again ("Update 2 is installed"; pressing that line still installs it).
- `update` (Bluetooth or telnet) shows `installed <number>` (0: not known; a flash written by the loader is not noted) and what is on the stick. Release numbers go from 1 to 63. `update start <release>` goes to the rescue core and installs it; the number must be the file's.
- In the rescue core, before anything is erased: the whole file is read and every part's checksum compared; board, layout, names and addresses are checked against the table in the firmware.
- Then only the parts that differ from the flash are written, 64 KB at a time, each compared after writing. At the end all parts are compared once more.
- **The Pico's own firmware** can be in the file too (part `pico`, made with `pico=<firmware.uf2>`), understood by `multi17` and newer; it is installed first, on trial (`docs/pico-updates.md`). It must have a higher image version than the one running, or the whole update is refused. Update 21 is such a file, with all five machines.
- **Interrupted** (power, stick pulled out): the Pico only keeps "an update is being written". The next start stops in the rescue core, which compares the parts again and writes the rest. It needs the stick.
- A file that is refused before the first erase changes nothing, and the next power-on goes to the machines.
- The rescue core itself is never in an update; it would refuse.

## No signature (the user, 2026-12-23)

A hobby project whose files go straight to friends and family: a key would be one more thing to go wrong, and losing it would mean a visit to every board. Checksums catch damaged files, not forged ones.
**If this ever becomes a product, or boards fetch updates by themselves, or files are published: add a signature first.** The header has the line `signature none` for it, and an older firmware refuses any other value.

## The file

4096 bytes of text, filled up with spaces, then the parts, each starting at a multiple of 4096. Numbers of parts in hex.

```
MULTICORE-UPDATE 1
release 12
text What it changes, up to 80 characters
board tangnano20k-dualdb9
layout 1
signature none
part beeb 170000 dd89a 3b1f0c22 1000        name, flash address, length, CRC-32, place in the file
end 5e0f11aa                                CRC-32 of everything above this line
```

`python tools/make_update.py make <image> <release> "<text>" beeb,atom` makes `fpga/out/updates/multicore-<release>.tup`; `check` checks one. With ROMs in it the name says `-private`: never publish those. Everyone who has one of these boards has licensed ROMs (user, 2026-12-23), so a `-private` file may go to them directly; it still never goes into this public repo or on a public page.

## A read that got lost (2026-12-23)

Update 2, started from the launcher, stopped at "reading the stick" while checking the file (nothing was changed; whole flash compared). One read had never ended. In the libraries: three disturbed packets in a row (2-3 ms) end a
transfer; the stick then still wants to send the rest and takes no new command, and nothing brought the two together again. That this is what happened that time is likely, not proven. Since `multi13`: 60 tries per packet, a lost transfer is reported
at once, and before a repeat the stick is reset the way USB's mass storage class says (`msc_recover()` in `mcu_hw.c`; `tools/patches/pio-usb-retry.patch`, `tinyusb-msc-lost.patch`). `usb` shows how often a read was repeated; `usb fault <n> [<after>]` loses
n packets on purpose (from 60 on a transfer is lost), after so many good ones (that part since `multi14`).
Tested on Multicore-1 with `multi13`: 100, 180 and several times 70 and 130 packets lost, 10 reads repeated, the 4.5 MB file right each time; all losses at the start of a read, so to do: in the middle of one.
In `multi12` the stick took no read after the reset; a "test unit ready" before the read helps (why is not known: it never named a reason).
