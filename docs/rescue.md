# The rescue core

**Status 2026-12-23: at address 0 of Multicore-1; every power-on goes through it, and all five machines start and switch.** On the board: stays when asked, checksums the whole flash (identical to the image), refuses its own area, writes a 64 KB block in 0.26 s after 0.11-0.15 s of erasing; picture good (user). Why it exists: acorn-tango's `docs/usb-stick-updates.md`, sections 6 to 9.
It sits at flash address 0 (576 KB), so it runs at every power-on. It is the only core that writes the Tang's flash, and it refuses its own area by itself.

- **Normal start:** the Pico tells it to go on, and it loads the Amiga core at 0x090000. Without a word from the Pico it goes on after 2.5 s. The screen stays dark meanwhile.
- **`rescue start`** (Bluetooth or telnet): the Pico notes it and steps through the chain to the rescue core, which then stays, with text on the screen. Once only: the note is cleared on arrival, so
  a power cycle, or `rescue end`, brings the machines back. There is no SD card and so no WiFi in the rescue core: Bluetooth only.
- For that the Atom core hands over to address 0, not to the Amiga: the chain is rescue, Amiga, Beeb, Master, Electron, Atom, rescue.
- **`flash info`**, **`flash crc <address> <length>`** (zlib's CRC-32; compares the flash with a file without the PC's loader), **`flash test <740000|750000|760000|770000>`** (erases, writes, reads and erases one
  unused 64 KB block, with times), **`flash refuse`** (asks the core to erase its own first and last block: it must say no). All in hex. 
- **`usb`**, **`usb read <file>`**, and in the rescue core **`usb write <address> <file>`**: a FAT32 stick in the hat's socket, only ever read. Writing goes 64 KB at a time (erase, write, compare) and only into
  0x4F0000-0x5CFFFF and 0x740000-0x77FFFF. A read that never ends gives an error after 5 s. Next: the update file.

## Files

- `fpga/rescue/rescue.v` (commands listed there), `tmds.v`; `build.py` -> `fpga/out/rescue.bin`: 577,178 bytes, 18% of the logic, no block RAM (with it the file would be 896 KB), timing met.
- `python fpga/rescue/build.py --font`, then `run_tests.sh` (WSL, 2 s): the core against a model of the flash chip that starts in NanoMig's continuous read mode: commands, every refusal, a command cut off half-way,
  a chip that never finishes, the hand-over, no Pico; and one frame of the screen as `fpga/build-rescue/screen.pbm`.
- Pico: `rp2040/rescue.c`; the chain in `rp2040/acorn.c` (`acorn_hop()`).
- `pico/tests/test_hop.py`: the stepping through the chain against a simulated one, also with cores missing or damaged.
- `tools/make_image.py u9-one <output> trial|rescue`: the flash image. An address is one field in a bitstream without a checksum, so the tested Atom core only gets another next address.
- `rescue_probe.v` and `measure.py` are the earlier size measurement and the stand-in (`measure.py pass`).

## Tried in this order (all done on Multicore-1); the same for another board

1. The Pico firmware `multi5` with these commands: works as before with the stand-in.
2. `trial`: the rescue core in the empty C64 space (0x4F0000), between the Atom and the Amiga; a power-on does not depend on it. Then `flash` commands.
3. `rescue`: at address 0. Undo: `fpga/out/sdram-fix/flash.bin`.
