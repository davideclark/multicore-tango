/* Pad buttons mapped to Amiga keys or joystick actions, per game and per Amiga port (amiga-tango).
 * Design: docs/pad-key-mapping-design-2026-11-28.md in the main repo.
 *
 * A pad's report reaches hid.c's joystick_push() as joy (bits 0-3 right/left/down/up, 4-7 A/B/X/Y =
 * PS4 Cross/Circle/Square/Triangle) and btn_extra (L1 R1 Share Options L2 R2 L3 R3). Before it goes to
 * the Amiga port the pad has, padmap_apply() looks at that port's half of the live mapping: a mapped input
 * sends its key (down and up, through hid_key() as the shell's "key" command does) or adds its joystick
 * action to joy, and is taken out of what goes to the port, so a mapped Cross no longer fires.
 *
 * Shell (telnet and Bluetooth), titles named by section and their fixed card entry number (web/esp32-ids.json,
 * the screens' .idx id), e.g. games/17:
 *   padmap                                 the live mapping: "padmap: <title>|none", "2.cross=2c" lines, "OK <n>"
 *   padmap set <port> <input> <target>     port 1|2; target a USB usage code in hex, or up down left right fire fire2
 *   padmap clear [<port> [<input>]]
 *   padmap load <section>/<number>         that title's file made live (none: an empty mapping)
 *   padmap save <section>/<number>         the live mapping written as that title's file (empty: file removed)
 *   padmap show <section>/<number>         that title's file, without making it live ("(live)" if it is the live one)
 *   padmap set|clear <section>/<number> ...  edit that title's file (the Controls pages); if it is the live title,
 *                                          the change is live at once ("OK live"), so it can be tried in the game
 * Files: /sd/Launcher/padmaps/<section>-<number>.txt, one "<port>.<input>=<target>" per line.
 * "reset hold" (Play's first step) clears the live mapping: telnetd.c calls padmap_clear_all().
 *
 * Without Play (2026-12-05): whenever a disk goes into DF0, however (OSD, "mount", the disks mounted at power-on),
 * sdc.c calls padmap_disk_inserted(): the disk's file name is looked up in PADMAP_DIR/disks/<c>.txt (c = the
 * name's first character in lower case, a-z or 0-9, else "_"; lines "<file name> TAB <section>/<number>", made on
 * the PC by tools/make_padmap_disks.py from the catalogue, every game and demo disk) and that title's file is
 * made live: a title without a file gives an empty mapping, so the last game's keys never carry over to the next.
 * A disk not listed there (My disks, the WHDLoad launch disk) leaves the mapping as it is.
 * "padmap load" (Play) also writes PADMAP_DIR/last.txt (the title, then DF0's file name or "-"); at power-on
 * padmap_boot() loads that title again if DF0 still holds the same disk and nothing was found for it, which
 * covers WHDLoad games (DF0 = the shared launch disk). Older Picos ignore both files.
 *
 * The D-pad and the left stick: up/down/left/right are the D-pad, lup/ldown/lleft/lright the left stick. A port's
 * half that maps none of the stick inputs keeps the old meaning (up..right = both: hid.c merges them, the D-pad
 * first), so older files work as before; once it maps one, the two are apart and what is left unmapped of either
 * still moves the joystick (the D-pad's directions first).
 *
 * Not mappable: the button [MENU] GAMEPAD_TRIGGER names (Options here: it opens the OSD), the right stick
 * (the pad mouse), the PS button and the touchpad. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "hid.h"
#include "inifile.h"
#include "padmap.h"
#include "sdc.h"
#include "lib.h"

#define PADMAP_DIR    CARD_MOUNTPOINT "/Launcher/padmaps"
#define MAX_PADS      8                 /* hid.c's joystick_map is 8 bits */
#define FILE_MAX      1024              /* 30 lines of at most 20 characters fit easily */

/* the inputs, as bits of joy | btn_extra << 8 | the left stick's own directions << 16 */
#define STICK_BITS 0xf0000u
static const struct { const char *name; uint32_t bit; } inputs[] = {
  { "up", 0x0008 }, { "down", 0x0004 }, { "left", 0x0002 }, { "right", 0x0001 },
  { "lup", 0x80000 }, { "ldown", 0x40000 }, { "lleft", 0x20000 }, { "lright", 0x10000 },
  { "cross", 0x0010 }, { "circle", 0x0020 }, { "square", 0x0040 }, { "triangle", 0x0080 },
  { "l1", 0x0100 }, { "r1", 0x0200 }, { "share", 0x0400 },
  { "l2", 0x1000 }, { "r2", 0x2000 }, { "l3", 0x4000 }, { "r3", 0x8000 },
};
#define NINPUTS ((int)(sizeof(inputs) / sizeof(inputs[0])))

/* joystick actions: bits of joy */
static const struct { const char *name; uint8_t bit; } actions[] = {
  { "up", 0x08 }, { "down", 0x04 }, { "left", 0x02 }, { "right", 0x01 }, { "fire", 0x10 }, { "fire2", 0x20 },
};
#define NACTIONS ((int)(sizeof(actions) / sizeof(actions[0])))

enum { KIND_NONE = 0, KIND_KEY, KIND_JOY };
typedef struct { uint8_t kind, val; } target_t;
typedef target_t mapping_t[PADMAP_PORTS][NINPUTS];

static mapping_t live;
static char live_title[24] = "";          /* "games/17", or "" when the mapping was set by hand or is empty */
static uint8_t held[MAX_PADS][NINPUTS];   /* the key each pad holds down for an input (0 = none) */
static uint8_t last_port[MAX_PADS] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static SemaphoreHandle_t lock;

static void pm_lock(void) {
  if(!lock) {
    taskENTER_CRITICAL();
    if(!lock) lock = xSemaphoreCreateMutex();
    taskEXIT_CRITICAL();
  }
  xSemaphoreTake(lock, portMAX_DELAY);
}
static void pm_unlock(void) { xSemaphoreGive(lock); }

static bool key_ok(unsigned v) { return (v >= 0x04 && v <= 0x65) || (v >= 0xe0 && v <= 0xe7); }

/* the bit of the button [MENU] GAMEPAD_TRIGGER names (as joystick_push() reads it), 0 if none */
static uint16_t menu_bit(void) {
  int b = hid_gamepad_trigger();
  if(b >= 0 && b < 4) return (uint16_t)(0x10 << b);
  if(b >= 4 && b < 12) return (uint16_t)(0x100 << (b - 4));
  return 0;
}

static int input_index(const char *name) {
  for(int i = 0; i < NINPUTS; i++)
    if(!strcasecmp(name, inputs[i].name)) return i;
  return -1;
}

/* "2c" or "up" -> a target; false if neither */
static bool parse_target(const char *s, target_t *t) {
  for(int i = 0; i < NACTIONS; i++)
    if(!strcasecmp(s, actions[i].name)) { t->kind = KIND_JOY; t->val = actions[i].bit; return true; }
  char *end;
  unsigned long v = strtoul(s, &end, 16);
  if(!*s || *end || !key_ok((unsigned)v)) return false;
  t->kind = KIND_KEY;
  t->val = (uint8_t)v;
  return true;
}

static void target_text(const target_t *t, char *buf, size_t n) {
  if(t->kind == KIND_JOY) {
    for(int i = 0; i < NACTIONS; i++)
      if(actions[i].bit == t->val) { snprintf(buf, n, "%s", actions[i].name); return; }
  }
  snprintf(buf, n, "%02x", t->val);
}

/* lifts the keys one pad holds; call with the lock held */
static void release_pad_locked(uint8_t pad) {
  for(int k = 0; k < NINPUTS; k++)
    if(held[pad][k]) {
      hid_key(held[pad][k], HID_KEY_UP);
      held[pad][k] = 0;
    }
}

static void release_all_locked(void) {
  for(uint8_t p = 0; p < MAX_PADS; p++) release_pad_locked(p);
}

void padmap_pad_release(uint8_t js_index) {
  if(js_index >= MAX_PADS) return;
  pm_lock();
  release_pad_locked(js_index);
  last_port[js_index] = 0xff;
  pm_unlock();
}

void padmap_clear_all(void) {
  pm_lock();
  release_all_locked();
  memset(live, 0, sizeof(live));
  live_title[0] = '\0';
  pm_unlock();
}

/* true if the port's half maps any of the left stick's own inputs; call with the lock held */
static bool maps_stick_locked(uint8_t port) {
  for(int k = 0; k < NINPUTS; k++)
    if((inputs[k].bit & STICK_BITS) && live[port][k].kind != KIND_NONE) return true;
  return false;
}

void padmap_apply(uint8_t js_index, uint8_t port, uint8_t *joy, uint8_t *btn_extra, uint8_t dirs) {
  if(js_index >= MAX_PADS || port >= PADMAP_PORTS) return;
  pm_lock();
  if(last_port[js_index] != port) {        /* moved to the other port (the pad in port 2 went): new half */
    release_pad_locked(js_index);
    last_port[js_index] = port;
  }
  uint32_t w = (uint32_t)(*joy | (*btn_extra << 8));
  /* The D-pad and the left stick apart only when this half maps a stick input: otherwise up..right are joy's
     merged directions (the D-pad, or the stick when the D-pad is centred), as before the stick inputs existed,
     so older mapping files work as they did */
  bool split = dirs != PADMAP_DIRS_MERGED && maps_stick_locked(port);
  if(split) w = (w & ~0x0fu) | (dirs & 0x0fu) | ((uint32_t)(dirs >> 4) << 16);
  uint8_t add = 0;
  for(int k = 0; k < NINPUTS; k++) {
    const target_t *t = &live[port][k];
    if(t->kind == KIND_NONE) continue;
    bool down = w & inputs[k].bit;
    w &= ~inputs[k].bit;
    if(t->kind == KIND_JOY) {
      if(down) add |= t->val;
    } else if(down && !held[js_index][k]) {
      held[js_index][k] = t->val;
      hid_key(t->val, HID_KEY_DOWN);
    } else if(!down && held[js_index][k]) {
      hid_key(held[js_index][k], HID_KEY_UP);
      held[js_index][k] = 0;
    }
  }
  pm_unlock();
  /* what is left of the directions goes to the port: the D-pad's, or the stick's when the D-pad has none left */
  uint8_t d = (uint8_t)(w & 0x0f), st = (uint8_t)((w >> 16) & 0x0f);
  *joy = (uint8_t)((w & 0xf0) | (d ? d : st) | add);
  *btn_extra = (uint8_t)((w >> 8) & 0xff);
}

bool padmap_claims(uint8_t btn_extra) {
  if(!btn_extra) return false;
  uint32_t w = (uint32_t)(btn_extra << 8);
  bool any = false;
  pm_lock();
  for(int p = 0; p < PADMAP_PORTS && !any; p++)
    for(int k = 0; k < NINPUTS; k++)
      if(live[p][k].kind != KIND_NONE && (w & inputs[k].bit)) { any = true; break; }
  pm_unlock();
  return any;
}

uint8_t padmap_mouse_buttons(uint8_t js_index, uint8_t btns) {
  if(!btns) return 0;
  uint8_t port = hid_joystick_port(js_index, 0);
  if(port == NO_JOYSTICK) {
    if(!padmap_claims((uint8_t)(btns & 0x03))) return btns;   /* L1/R1 mapped nowhere: plain mouse buttons */
    port = hid_joystick_port(js_index, 0x01);                  /* a mapped L1/R1 press claims a port */
    if(port == NO_JOYSTICK) return btns;
  }
  pm_lock();
  if(live[port][input_index("l1")].kind != KIND_NONE) btns &= (uint8_t)~0x01;
  if(live[port][input_index("r1")].kind != KIND_NONE) btns &= (uint8_t)~0x02;
  pm_unlock();
  return btns;
}

/* ---- titles and files ---------------------------------------------------------------------------------- */

/* "games/17" -> "/sd/Launcher/padmaps/games-17.txt"; false unless it is <letters>/<number> */
#define DISKS_DIR  PADMAP_DIR "/disks"
#define PIECE      4096
#define LAST_FILE  PADMAP_DIR "/last.txt"

static bool title_path(const char *title, char *path, size_t n) {
  const char *slash = strchr(title, '/');
  if(!slash || slash == title || slash - title > 12 || !slash[1] || strlen(slash + 1) > 6) return false;
  for(const char *c = title; c < slash; c++)
    if(*c < 'a' || *c > 'z') return false;
  for(const char *c = slash + 1; *c; c++)
    if(*c < '0' || *c > '9') return false;
  snprintf(path, n, PADMAP_DIR "/%.*s-%s.txt", (int)(slash - title), title, slash + 1);
  return true;
}

static int count(const mapping_t m) {
  int n = 0;
  for(int p = 0; p < PADMAP_PORTS; p++)
    for(int k = 0; k < NINPUTS; k++)
      if(m[p][k].kind != KIND_NONE) n++;
  return n;
}

/* parses a file's text into m; lines it does not understand are skipped (a newer client's input names) */
static void parse_file(char *text, mapping_t m, uint16_t menu) {
  memset(m, 0, sizeof(mapping_t));
  for(char *line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
    char in[16], tg[8];
    int port;
    if(sscanf(line, "%d.%15[^=]=%7s", &port, in, tg) != 3 || (port != 1 && port != 2)) continue;
    int k = input_index(in);
    target_t t;
    if(k < 0 || inputs[k].bit == menu || !parse_target(tg, &t)) continue;
    m[port == 2 ? 0 : 1][k] = t;
  }
}

static FRESULT write_file(const char *path, const mapping_t m) {
  char text[FILE_MAX], tmp[104], tg[8];
  size_t len = 0;
  for(int p = 0; p < PADMAP_PORTS; p++)
    for(int k = 0; k < NINPUTS; k++)
      if(m[p][k].kind != KIND_NONE) {
        target_text(&m[p][k], tg, sizeof(tg));
        len += (size_t)snprintf(text + len, sizeof(text) - len, "%d.%s=%s\n", p == 0 ? 2 : 1, inputs[k].name, tg);
      }
  snprintf(tmp, sizeof(tmp), "%s.new", path);

  FIL f;
  UINT done = 0;
  sdc_lock();
  FRESULT r = f_mkdir(CARD_MOUNTPOINT "/Launcher");
  if(r == FR_OK || r == FR_EXIST) r = f_mkdir(PADMAP_DIR);
  if(r == FR_OK || r == FR_EXIST) r = f_open(&f, tmp, FA_CREATE_ALWAYS | FA_WRITE);
  if(r == FR_OK) {
    r = f_write(&f, text, (UINT)len, &done);
    FRESULT c = f_close(&f);
    if(r == FR_OK && done != len) r = FR_DISK_ERR;
    if(r == FR_OK) r = c;
  }
  if(r == FR_OK) {
    FRESULT u = f_unlink(path);
    r = (u == FR_OK || u == FR_NO_FILE) ? f_rename(tmp, path) : u;
  }
  if(r != FR_OK) f_unlink(tmp);
  sdc_unlock();
  return r;
}

/* reads a title's file into m (no file: an empty mapping); FR_OK or the error */
static FRESULT read_file(const char *path, mapping_t m) {
  char *text = pvPortMalloc(FILE_MAX + 1);   /* not static: the OSD and power-on load mappings too (disks.txt) */
  if(!text) return FR_NOT_ENOUGH_CORE;
  FIL f;
  UINT got = 0;
  sdc_lock();
  FRESULT r = f_open(&f, path, FA_READ);
  if(r == FR_OK) {
    r = f_read(&f, text, FILE_MAX, &got);
    f_close(&f);
  }
  sdc_unlock();
  if(r == FR_NO_FILE || r == FR_NO_PATH) { got = 0; r = FR_OK; }
  text[r == FR_OK ? got : 0] = '\0';
  parse_file(text, m, menu_bit());
  vPortFree(text);
  return r;
}

/* writes m as a title's file, or removes the file when m is empty */
static FRESULT store_file(const char *path, const mapping_t m) {
  if(count(m)) return write_file(path, m);
  sdc_lock();
  FRESULT r = f_unlink(path);
  sdc_unlock();
  return (r == FR_NO_FILE || r == FR_NO_PATH) ? FR_OK : r;
}

/* ---- loading without Play ------------------------------------------------------------------------------ */

static const char *base_name(const char *p) {
  const char *b = strrchr(p, '/');
  return b ? b + 1 : p;
}

/* makes a title's file the live mapping; FR_OK or the read error. n: how many inputs it maps */
static FRESULT load_live(const char *title, int *n) {
  char path[96];
  mapping_t m;
  if(!title_path(title, path, sizeof(path))) return FR_INVALID_NAME;
  FRESULT r = read_file(path, m);
  if(r != FR_OK) return r;
  pm_lock();
  release_all_locked();
  memcpy(live, m, sizeof(live));
  snprintf(live_title, sizeof(live_title), "%s", title);
  pm_unlock();
  if(n) *n = count(m);
  return FR_OK;
}

/* the title a disk belongs to, from its DISKS_DIR file (read in pieces, the card lock held only for each piece, so the
   core's floppy reads are not held up while a long list is searched); false if not listed or no list */
static bool disk_title(const char *disk, char *title, size_t tn) {
  char path[sizeof(DISKS_DIR) + 8];
  char c = (char)tolower((unsigned char)disk[0]);
  snprintf(path, sizeof(path), DISKS_DIR "/%c.txt", ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) ? c : '_');
  char *buf = pvPortMalloc(PIECE + 1);
  if(!buf) return false;
  bool found = false;
  size_t dl = strlen(disk);
  FSIZE_t pos = 0;
  for(;;) {
    FIL f;
    UINT got = 0;
    sdc_lock();
    FRESULT r = f_open(&f, path, FA_READ);
    if(r == FR_OK) {
      r = f_lseek(&f, pos);
      if(r == FR_OK) r = f_read(&f, buf, PIECE, &got);
      f_close(&f);
    }
    sdc_unlock();
    if(r != FR_OK || !got) break;
    buf[got] = '\0';
    /* the file's last piece: all of it; otherwise up to its last whole line (the rest comes in the next piece) */
    char *end = got < PIECE ? buf + got : strrchr(buf, '\n');
    if(!end) break;                  /* a line longer than the piece: not ours */
    *end = '\0';
    for(char *line = buf; line && line <= end; ) {
      char *next = strchr(line, '\n');
      if(next) *next++ = '\0';
      char *tab = strchr(line, '\t');
      if(tab && (size_t)(tab - line) == dl && !strncasecmp(line, disk, dl)) {
        char *t = tab + 1, *cr = strchr(t, '\r');
        if(cr) *cr = '\0';
        snprintf(title, tn, "%s", t);
        found = true;
        break;
      }
      line = next;
    }
    if(found || got < PIECE) break;   /* found, or that was the end of the file */
    pos += (FSIZE_t)(end - buf) + 1;
  }
  vPortFree(buf);
  return found;
}

void padmap_disk_inserted(int drive, const char *path) {
  if(drive != 0 || !path) return;
  char title[sizeof(live_title)];
  int found = lib_disk_title(path, title, sizeof(title));      /* the title list on the card */
  if(found == 0) return;
  if(found < 0 && !disk_title(base_name(path), title, sizeof(title))) return;   /* no list yet: the older index */
  int n = 0;
  FRESULT r = load_live(title, &n);
  printf("padmap: DF0 %s -> %s, %d mapped (%d)\r\n", base_name(path), title, n, (int)r);
}

/* remembered by "padmap load": the title and the disk in DF0 then */
static void write_last(const char *title) {
  char text[96];
  const char *df0 = sdc_get_image_name(0);
  int len = snprintf(text, sizeof(text), "%s\n%s\n", title, df0 ? base_name(df0) : "-");
  FIL f;
  UINT done;
  sdc_lock();
  if(f_open(&f, LAST_FILE, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK) {
    f_write(&f, text, (UINT)len, &done);
    f_close(&f);
  }
  sdc_unlock();
}

void padmap_boot(void) {
  pm_lock();
  bool have = live_title[0] != '\0';
  pm_unlock();
  if(have) return;                    /* DF0's disk named its title (disks/) */
  char text[96];
  FIL f;
  UINT got = 0;
  sdc_lock();
  FRESULT r = f_open(&f, LAST_FILE, FA_READ);
  if(r == FR_OK) {
    r = f_read(&f, text, sizeof(text) - 1, &got);
    f_close(&f);
  }
  sdc_unlock();
  if(r != FR_OK || !got) return;
  text[got] = '\0';
  char title[sizeof(live_title)], disk[72];
  if(sscanf(text, "%23[^\r\n]%*[\r\n]%71[^\r\n]", title, disk) != 2) return;
  const char *df0 = sdc_get_image_name(0);
  if(strcasecmp(disk, df0 ? base_name(df0) : "-")) return;    /* another disk now: not that game */
  int n = 0;
  r = load_live(title, &n);
  printf("padmap: last title %s again (DF0 %s), %d mapped (%d)\r\n", title, disk, n, (int)r);
}

/* ---- the shell command ---------------------------------------------------------------------------------- */

static void print_mapping(const char *head, const mapping_t m, padmap_out_fn out, void *ctx) {
  char line[48], tg[8];
  snprintf(line, sizeof(line), "padmap: %s\r\n", head);
  out(ctx, line);
  int n = 0;
  for(int p = 0; p < PADMAP_PORTS; p++)
    for(int k = 0; k < NINPUTS; k++)
      if(m[p][k].kind != KIND_NONE) {
        target_text(&m[p][k], tg, sizeof(tg));
        snprintf(line, sizeof(line), "%d.%s=%s\r\n", p == 0 ? 2 : 1, inputs[k].name, tg);
        out(ctx, line);
        n++;
      }
  snprintf(line, sizeof(line), "OK %d\r\n", n);
  out(ctx, line);
}

static const char *usage =
  "usage: padmap [show <title> | set [<title>] <port> <input> <key hex|up|down|left|right|fire|fire2> |\r\n"
  "              clear [<title>] [<port> [<input>]] | load <title> | save <title>]\r\n"
  "  title <section>/<number> (e.g. games/17): its file; without one, the live mapping\r\n"
  "  ports 1|2; inputs up down left right lup ldown lleft lright cross circle square triangle l1 r1 l2 r2 l3 r3 share\r\n";

static void bad_title(padmap_out_fn out, void *ctx) {
  out(ctx, "ERROR: title must be <section>/<number>, e.g. games/17\r\n");
}

static void file_error(const char *what, const char *path, FRESULT r, padmap_out_fn out, void *ctx) {
  char line[160];
  snprintf(line, sizeof(line), "ERROR: cannot %s %s (%d)\r\n", what, path, (int)r);
  out(ctx, line);
}

void padmap_command(const char *args, padmap_out_fn out, void *ctx) {
  char verb[8] = "", w[4][24] = { "", "", "", "" };
  int n = sscanf(args, "%7s %23s %23s %23s %23s", verb, w[0], w[1], w[2], w[3]);
  char line[160], path[96];

  if(n < 1) {
    mapping_t m;
    char head[sizeof(live_title)];
    pm_lock();
    memcpy(m, live, sizeof(m));
    snprintf(head, sizeof(head), "%s", live_title[0] ? live_title : (count(m) ? "(not saved)" : "none"));
    pm_unlock();
    print_mapping(head, m, out, ctx);
    return;
  }

  if(!strcasecmp(verb, "show")) {
    if(n != 2 || !title_path(w[0], path, sizeof(path))) { bad_title(out, ctx); return; }
    mapping_t m;
    FRESULT r = read_file(path, m);
    if(r != FR_OK) { file_error("read", path, r, out, ctx); return; }
    pm_lock();
    bool is_live = !strcmp(live_title, w[0]);
    pm_unlock();
    snprintf(line, sizeof(line), "%s%s", w[0], is_live ? " (live)" : "");
    print_mapping(line, m, out, ctx);
    return;
  }

  if(!strcasecmp(verb, "set") || !strcasecmp(verb, "clear")) {
    bool set = !strcasecmp(verb, "set");
    const char *title = strchr(w[0], '/') ? w[0] : NULL;   /* "games/17 2 cross 2c": that title's file */
    char (*a)[24] = title ? w + 1 : w;
    int na = n - 1 - (title ? 1 : 0);
    int port = na >= 1 ? atoi(a[0]) : 0, k = -1;
    target_t t = { KIND_NONE, 0 };
    if(title && !title_path(title, path, sizeof(path))) { bad_title(out, ctx); return; }
    if((set && na != 3) || (!set && na > 2) || (na >= 1 && port != 1 && port != 2)) { out(ctx, usage); return; }
    if(na >= 2 && (k = input_index(a[1])) < 0) {
      snprintf(line, sizeof(line), "ERROR: no input '%s'\r\n", a[1]);
      out(ctx, line);
      return;
    }
    if(k >= 0 && inputs[k].bit == menu_bit()) {
      snprintf(line, sizeof(line), "ERROR: %s opens the menu\r\n", inputs[k].name);
      out(ctx, line);
      return;
    }
    if(set && !parse_target(a[2], &t)) {
      snprintf(line, sizeof(line), "ERROR: '%s' is not a key or joystick action\r\n", a[2]);
      out(ctx, line);
      return;
    }
    mapping_t m;
    if(title) {
      FRESULT r = read_file(path, m);
      if(r != FR_OK) { file_error("read", path, r, out, ctx); return; }
    } else {
      pm_lock();
      memcpy(m, live, sizeof(m));
      pm_unlock();
    }
    for(int p = 0; p < PADMAP_PORTS; p++)
      for(int i = 0; i < NINPUTS; i++)
        if((na < 1 || p == (port == 2 ? 0 : 1)) && (k < 0 || i == k)) m[p][i] = set ? t : (target_t){ KIND_NONE, 0 };
    if(title) {
      FRESULT r = store_file(path, m);
      if(r != FR_OK) { file_error("write", path, r, out, ctx); return; }
    }
    pm_lock();
    bool apply = !title || !strcmp(live_title, title);    /* the running game's file: try it at once */
    if(apply) {
      release_all_locked();                                /* nothing stays held under a mapping that changed */
      memcpy(live, m, sizeof(live));
      if(!title) live_title[0] = '\0';                     /* edited by hand: no longer exactly the file */
    }
    pm_unlock();
    out(ctx, title && apply ? "OK live\r\n" : "OK\r\n");
    return;
  }

  if(!strcasecmp(verb, "load") || !strcasecmp(verb, "save")) {
    if(n != 2 || !title_path(w[0], path, sizeof(path))) { bad_title(out, ctx); return; }
    mapping_t m;
    if(!strcasecmp(verb, "load")) {
      int nm = 0;
      FRESULT r = load_live(w[0], &nm);
      if(r != FR_OK) { file_error("read", path, r, out, ctx); return; }
      write_last(w[0]);
      snprintf(line, sizeof(line), "OK %d mapped\r\n", nm);
    } else {
      pm_lock();
      memcpy(m, live, sizeof(m));
      pm_unlock();
      FRESULT r = store_file(path, m);
      if(r != FR_OK) { file_error("write", path, r, out, ctx); return; }
      pm_lock();
      snprintf(live_title, sizeof(live_title), "%s", w[0]);
      pm_unlock();
      snprintf(line, sizeof(line), count(m) ? "OK %d saved\r\n" : "OK removed\r\n", count(m));
    }
    out(ctx, line);
    return;
  }

  out(ctx, usage);
}
