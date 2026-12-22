// padmap.h: gamepad buttons mapped to Amiga keys or joystick actions, per game and per Amiga port (amiga-tango).
// Design: docs/pad-key-mapping-design-2026-11-28.md in the main repo.
#ifndef PADMAP_H
#define PADMAP_H

#include <stdbool.h>
#include <stdint.h>

#define PADMAP_PORTS  2     // Amiga joystick index 0 = port 2 (joystick port), 1 = port 1 (mouse port)

typedef void (*padmap_out_fn)(void *ctx, const char *s);

// the shell command: padmap, padmap set|clear|load|save ...; args is the rest of the line after "padmap"
void padmap_command(const char *args, padmap_out_fn out, void *ctx);

// the live mapping goes (Play's "reset hold" calls this, so a client that knows nothing about mappings
// never leaves the last game's mapping on); every mapped key held is released
void padmap_clear_all(void);

// hid.c, for each pad report about to go to Amiga port 'port' (0/1): mapped inputs send their keys and
// are taken out of joy/btn_extra, joystick-action targets are added to joy. dirs: the D-pad's own directions
// (bits 0-3, as joy's) and the left stick's (bits 4-7), or PADMAP_DIRS_MERGED for a pad that only gives joy's
// merged directions (then the stick inputs lup..lright are never pressed and up..right mean both, as before)
#define PADMAP_DIRS_MERGED 0xff
void padmap_apply(uint8_t js_index, uint8_t port, uint8_t *joy, uint8_t *btn_extra, uint8_t dirs);

// hid.c: true if any of the pressed btn_extra bits is mapped on either port (a press of one then claims an
// Amiga port, as a joystick button does)
bool padmap_claims(uint8_t btn_extra);

// hid.c: the pad mouse's buttons (bit 0 = L1, bit 1 = R1) with those mapped on the pad's port taken out
uint8_t padmap_mouse_buttons(uint8_t js_index, uint8_t btns);

// hid.c: a pad went (disconnected) or the OSD took it over: lift the keys it holds
void padmap_pad_release(uint8_t js_index);

// sdc.c: a disk image went into a drive (path: its full path on the card); for DF0 the title it belongs to
// (disks.txt on the card) has its mapping made live
void padmap_disk_inserted(int drive, const char *path);

// main.c, after the disks are mounted at power-on: the last title Play loaded, again, if DF0 still holds the
// disk it had then and DF0's disk named no title itself
void padmap_boot(void);

#endif
