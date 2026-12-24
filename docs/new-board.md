# Setting up another board as a copy (done once, Nigel-1, 2026-12-24, about 45 minutes)

Power supply unplugged while a USB cable is in; one Tang on the PC at a time; never Amiga-1, Acorn-1 or Multicore-1 (check the Pico's serial).

1. **Card, 64 GB or more.** Multicore-1's card (board off) copied to a folder on the PC with robocopy (13.3 GB, 5 min). New card: `format E: /FS:FAT32 /V:<label> /Q /A:32K` (Windows 11 does this above 32 GB; partition type 12). **`BEEB.MMB` first, alone**, then
   `python tools/place_beeb.py E <label>` (must say one piece in the first 4 GB), then the rest (`robocopy /E /MT:8 /J`, 60,850 files, 10 min). Leave out `System Volume Information`. Change `NAME` and `HOSTNAME` in the card's `config.ini`. It holds the WiFi password too: replace the network before the board goes to somebody else.
2. **Pico** (BOOTSEL held, Pico's cable only): `python tools/pico_split.py --serial <its serial> split firmware/<newest>.uf2`. It backs up, writes the two halves' table and the firmware, and compares.
3. **Tang** (BOOTSEL held, Tang's cable only): read 1 MB with openFPGALoader first; `Jedec ID : ff` means read again, never write. Then `-b tangnano20k --external-flash -o 0 <flash.bin>` (75 s).
4. Unplug and plug in again (BOOTSEL held). **Clock chip** (the Acorns need it): `python tools/bl616_console.py --wait 900 COM7 "pll P0:35,1217,3125 D0@P0:32,96,125 D1@P0:36,0,1 D2@P0:6,346,625 O0@D0 O1@D1 O2@D2" pll_clk "pll_clk -s" pll_clk`: 27 / 24.576 / 135 MHz, all EN, "save success".
   "Access is denied": another program has the port; the tool with `--wait`, started before plugging in, gets it first. Then read the whole flash and compare; after an `ff`, read again.
5. Card in, power supply on: `python tools/pico_cmd.py --board <name> version machine`, then each machine once.
