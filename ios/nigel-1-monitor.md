# Nigel-1: no picture on Dell monitors (fixed 2026-12-26, at Nigel's)

**Fix: Amiga menu (F12), System, Video: NTSC and Settings, Screen: Standard, then Save settings.** Over Bluetooth:

    python3 tools/pico_cmd.py --board Nigel-1 "set V 1" "set W 0" "save quiet" set

`set` must then show `V=1` and `W=0`. `save quiet` says so if the file couldn't be written; plain `save` always answers OK.

- **Before:** `V=0 W=2` (PAL, Wide), as the card was copied from Multicore-1.
- **Dell P2317H:** "The current input timing is not supported by the monitor display" with PAL + Wide; **works with NTSC + Standard** (user).
  Which of the two settings it needed wasn't tried separately.
- **Dell 1908FP** (1280x1024, DVI only, through an HDMI-to-DVI adapter): "Cannot display this video mode". Blank after the change to NTSC + Standard;
  the Amiga wasn't restarted and the menu not seen, so not known whether it can work.
- **Why:** both Dells are listed for 56-76 Hz; PAL is 50 Hz. Wide sends a wider picture than the mode it declares, which Steve's Samsung refused
  too (there Standard alone was enough: amiga-tango, `docs/steves-amiga-2026-11-19.md`).
- **Not saved = lost at a power-off:** the first try on the P2317H failed because the board had restarted with the old settings.
- **NTSC's price:** PAL games run about 20% fast and some may lose the bottom of the picture. On a screen that takes 50 Hz: `set V 0`, keep Standard.
- **Not tried on these monitors:** a power-off and on after saving, and the Acorns and the C64. The two settings are the Amiga's only.
