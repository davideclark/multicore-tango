# Nigel-1: no picture on Dell monitors (fixed 2026-12-26, at Nigel's)

**Fix: Amiga menu (F12), Settings, Screen: Standard, then Save settings.** Video stays on PAL. Over Bluetooth:

    python3 tools/pico_cmd.py --board Nigel-1 "set V 0" "set W 0" "save quiet" set

`set` must then show `V=0` and `W=0`. `save quiet` says so if the file couldn't be written; plain `save` always answers OK.

- **Before:** `V=0 W=2` (PAL, Wide), as the card was copied from Multicore-1.
- **Dell P2317H:** "The current input timing is not supported by the monitor display" with PAL + Wide. Works with NTSC + Standard and with
  PAL + Standard (user), so Wide was the cause. It takes PAL's 50 Hz although a guide for its family lists 56-76 Hz. PAL + Standard is saved.
- **Dell 1908FPb** (part 0PM866, February 2008; 1280x1024, used by DVI through an HDMI-to-DVI adapter): "Cannot display this video mode". Blank after the change to NTSC + Standard;
  the Amiga wasn't restarted and the menu not seen, so not known whether it can work.
  Nigel stays with the P2317H (user).
- **Why:** Wide sends a wider picture than the mode it declares. Steve's Samsung refused it too, and Standard alone was the fix there
  (amiga-tango, `docs/steves-amiga-2026-11-19.md`).
- **If a screen refuses PAL + Standard:** `set V 1` (NTSC, 60 Hz). PAL games then run about 20% fast and some may lose the bottom of the picture.
- **Not saved = lost at a power-off:** the first try on the P2317H failed because the board had restarted with the old settings.
- **Not tried on these monitors:** a power-off and on after saving, and the Acorns and the C64 (a BBC Micro game was
  run there, its picture not asked about). The two settings are the Amiga's only.
