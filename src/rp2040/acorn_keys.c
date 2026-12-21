/* acorn_keys.c: what is printed on the key is what the Acorn gets (acorn-tango).
 *
 * The cores map PS/2 keys to Acorn keys by position, and the Acorns have many symbols in other places than an Amiga or
 * PC keyboard. So a key with a symbol is looked up in the layout of the keyboard it is on (keyboards[]), and that symbol in
 * the machine's own layout (acorn[]): which key, and whether Shift (Electron: or Ctrl) has to be down for it. While such a
 * key is held the core gets that Shift instead of the real one. All other keys pass as they are.
 *
 * Mode "positions" (for games) passes every key by position. Ctrl + right Alt + K switches between the two, and so does the
 * on-screen menu's "Keyboard:" (its 'K'; "PC keys:" is 'U', UK or US symbols on a PC keyboard). Both are kept in step.
 *
 * The A500's Caps Lock can't be held: its keyboard reports "down" when the light comes on and "up" when it goes off. So each
 * of these is a short tap here. Games that steer with Caps Lock and Ctrl get them, in games mode, from its Ctrl and left Alt
 * (Atom: from Ctrl and left Amiga, as left Alt is REPT there). */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "task.h"

#include "../debug.h"
#include "../menu.h"
#include "../ps2helper.h"
#include "acorn.h"

#define FOLLOW 2          // Shift or Ctrl as they really are
#define U_BREAK 0x45      // F12: Break in all four cores
#define U_COPY  0x4d      // End
#define U_CAPS  0x39
#define U_NONE  0

// modifier bits
#define M_CTRL  0x11
#define M_SHIFT 0x22
#define M_LGUI  0x08
#define M_LALT  0x04
#define M_RALT  0x40
#define M_RGUI  0x80

typedef struct { uint8_t usage, shift, ctrl; } target_t;

/* ---------------- the keyboards: the symbols without and with Shift. '`' is the Acorns' pound sign ---------------- */

typedef struct { uint8_t usage; char sym[3]; } keycap_t;

#define CAPS_COMMON \
  { 0x1e, "1!" }, { 0x21, "4$" }, { 0x22, "5%" }, { 0x23, "6^" }, { 0x24, "7&" }, { 0x25, "8*" }, { 0x26, "9(" }, { 0x27, "0)" }, \
  { 0x2d, "-_" }, { 0x2e, "=+" }, { 0x2f, "[{" }, { 0x30, "]}" }, { 0x33, ";:" }, { 0x36, ",<" }, { 0x37, ".>" }, { 0x38, "/?" }, \
  { 0x54, "//" }, { 0x55, "**" }, { 0x56, "--" }, { 0x57, "++" }, { 0x59, "11" }, { 0x5a, "22" }, { 0x5b, "33" }, { 0x5c, "44" }, \
  { 0x5d, "55" }, { 0x5e, "66" }, { 0x5f, "77" }, { 0x60, "88" }, { 0x61, "99" }, { 0x62, "00" }, { 0x63, ".." }, { 0x64, "\\|" }

// the user's A500 keyboard: US symbols, blank keys beside Return (here: pound) and left Shift (here: \ |); Num L/Scr L are ( )
static const keycap_t caps_a500[] = { CAPS_COMMON,
  { 0x1f, "2@" }, { 0x20, "3#" }, { 0x31, "\\|" }, { 0x32, "``" }, { 0x34, "'\"" }, { 0x35, "`~" }, { 0x53, "((" }, { 0x47, "))" }, { 0, "" } };
static const keycap_t caps_us[] = { CAPS_COMMON,
  { 0x1f, "2@" }, { 0x20, "3#" }, { 0x31, "\\|" }, { 0x32, "\\|" }, { 0x34, "'\"" }, { 0x35, "`~" }, { 0, "" } };
static const keycap_t caps_uk[] = { CAPS_COMMON,
  { 0x1f, "2\"" }, { 0x20, "3`" }, { 0x31, "#~" }, { 0x32, "#~" }, { 0x34, "'@" }, { 0x35, "``" }, { 0, "" } };

/* ---------------- the Acorns: symbol, key (as USB usage, the cores' positions), Shift, Ctrl ---------------- */

typedef struct { char sym; target_t t; } place_t;

#define PLACES_COMMON \
  { '1', { 0x1e, 0, FOLLOW } }, { '2', { 0x1f, 0, FOLLOW } }, { '3', { 0x20, 0, FOLLOW } }, { '4', { 0x21, 0, FOLLOW } }, \
  { '5', { 0x22, 0, FOLLOW } }, { '6', { 0x23, 0, FOLLOW } }, { '7', { 0x24, 0, FOLLOW } }, { '8', { 0x25, 0, FOLLOW } }, \
  { '9', { 0x26, 0, FOLLOW } }, { '0', { 0x27, 0, FOLLOW } }, \
  { '!', { 0x1e, 1, FOLLOW } }, { '"', { 0x1f, 1, FOLLOW } }, { '#', { 0x20, 1, FOLLOW } }, { '$', { 0x21, 1, FOLLOW } }, \
  { '%', { 0x22, 1, FOLLOW } }, { '&', { 0x23, 1, FOLLOW } }, { '\'', { 0x24, 1, FOLLOW } }, { '(', { 0x25, 1, FOLLOW } }, \
  { ')', { 0x26, 1, FOLLOW } }, { '-', { 0x2d, 0, FOLLOW } }, { '=', { 0x2d, 1, FOLLOW } }, { ';', { 0x33, 0, FOLLOW } }, \
  { '+', { 0x33, 1, FOLLOW } }, { ':', { 0x34, 0, FOLLOW } }, { '*', { 0x34, 1, FOLLOW } }, { ',', { 0x36, 0, FOLLOW } }, \
  { '<', { 0x36, 1, FOLLOW } }, { '.', { 0x37, 0, FOLLOW } }, { '>', { 0x37, 1, FOLLOW } }, { '/', { 0x38, 0, FOLLOW } }, \
  { '?', { 0x38, 1, FOLLOW } }

static const place_t places_bbc[] = { PLACES_COMMON,
  { '^', { 0x2e, 0, FOLLOW } }, { '~', { 0x2e, 1, FOLLOW } }, { '\\', { 0x64, 0, FOLLOW } }, { '|', { 0x64, 1, FOLLOW } },
  { '@', { 0x35, 0, FOLLOW } }, { '[', { 0x2f, 0, FOLLOW } }, { '{', { 0x2f, 1, FOLLOW } }, { ']', { 0x30, 0, FOLLOW } },
  { '}', { 0x30, 1, FOLLOW } }, { '_', { 0x31, 0, FOLLOW } }, { '`', { 0x31, 1, FOLLOW } }, { 0, { 0, 0, 0 } } };

// the Electron has these on its cursor and Copy keys (OS ROM: Ctrl + Copy, left, right, down, up = ] ~ \ } {)
static const place_t places_electron[] = { PLACES_COMMON,
  { '@', { 0x27, 1, FOLLOW } },
  { '[', { 0x4d, 1, FOLLOW } }, { '^', { 0x50, 1, FOLLOW } }, { '|', { 0x4f, 1, FOLLOW } }, { '_', { 0x51, 1, FOLLOW } }, { '`', { 0x52, 1, FOLLOW } },
  { ']', { 0x4d, 0, 1 } }, { '~', { 0x50, 0, 1 } }, { '\\', { 0x4f, 0, 1 } }, { '}', { 0x51, 0, 1 } }, { '{', { 0x52, 0, 1 } }, { 0, { 0, 0, 0 } } };

// the Atom has no { } | ~ _ or pound
static const place_t places_atom[] = { PLACES_COMMON,
  { '@', { 0x2e, 0, FOLLOW } }, { '^', { 0x2b, 0, FOLLOW } }, { '[', { 0x2f, 0, FOLLOW } }, { '\\', { 0x31, 0, FOLLOW } }, { ']', { 0x30, 0, FOLLOW } },
  { 0, { 0, 0, 0 } } };

/* ---------------- settings ---------------- */

#define KEYS_POSITIONS 1    // bits of acorn_keys_get()/set(), kept in the Pico's flash
#define KEYS_PC_US     2

static uint8_t mode, machine;
static void show(void);

void acorn_keys_init(int m) {
  machine = (uint8_t)(m & 3);
  mode = acorn_keys_get();
  show();
}

// the A500 keyboard's USB adapter is an Arduino Leonardo (amiga-tango firmware/amigakb)
uint8_t acorn_keys_layout(uint16_t vid, uint16_t pid) {
  return vid == 0x2341 && pid == 0x8036 ? ACORN_KEYS_A500 : ACORN_KEYS_PC;
}

/* ---------------- to the core ---------------- */

/* The core's FIFO holds 16 bytes and its PS/2 sender needs about 1 ms for each, so count what can still be in it */
static void pace(unsigned bytes) {
  static TickType_t empty_at;
  TickType_t now = xTaskGetTickCount();
  if((int32_t)(empty_at - now) < 0) empty_at = now;
  TickType_t pending = empty_at - now, room = pdMS_TO_TICKS(2 * (14 - bytes));
  if(pending > room) vTaskDelay(pending - room);
  empty_at += pdMS_TO_TICKS(2 * bytes);
}

static void send(uint8_t code, bool mod, bool down) {
  pace(3);
  if(down) kbd_tx_hid_ps2_make(code, mod);
  else     kbd_tx_hid_ps2_break(code, mod);
}

static uint8_t phys;                  // the modifiers that are really down
static uint8_t caps_ctrl;             // the Ctrl keys among them that are Caps Lock now (A500 keyboard, games mode)
static bool as_ctrl;                  // left Alt or left Amiga is down as Ctrl (the same)
static uint8_t core_alt;              // the Alt keys that are down in the core
static bool core_shift, core_ctrl;    // and what the core was told
static struct { uint8_t usage, layout; target_t t; } held[12];    // the keys that are down, newest last
static int n_held;

// the newest key decides about Shift and Ctrl
static void set_modifiers(const target_t *t) {
  bool s = (phys & M_SHIFT) != 0, c = as_ctrl || (phys & ~caps_ctrl & M_CTRL) != 0;
  if(t && t->shift != FOLLOW) s = t->shift;
  if(t && t->ctrl  != FOLLOW) c = t->ctrl;
  if(s != core_shift) send(1, true, core_shift = s);
  if(c != core_ctrl)  send(0, true, core_ctrl  = c);
}

static void update_modifiers(void) {
  set_modifiers(n_held ? &held[n_held - 1].t : NULL);
}

static void alt(uint8_t code, bool down) {
  uint8_t bit = (uint8_t)(1 << code);
  // left Alt is Shift Lock on the Beeb and Master: every symbol would come out wrong
  if(down && bit == M_LALT && machine < ACORN_ELECTRON && !(mode & KEYS_POSITIONS)) return;
  if(down == ((core_alt & bit) != 0)) return;
  core_alt ^= bit;
  send(code, true, down);
}

static target_t translate(uint8_t layout, uint8_t usage) {
  target_t t = { usage, FOLLOW, FOLLOW }, none = { U_NONE, FOLLOW, FOLLOW };

  // Break: Del on the A500 keyboard, Pause on a PC's (F12 opens the menu here). Both work with Shift and Ctrl
  if(usage == (layout == ACORN_KEYS_A500 ? 0x4c : 0x48)) { t.usage = U_BREAK; return t; }
  if(mode & KEYS_POSITIONS) return t;

  if(usage == 0x58) { t.usage = 0x28; return t; }     // keypad Enter
  if(usage == 0x4c) { t.usage = 0x2a; return t; }     // Del
  if(machine == ACORN_ATOM) {                         // two cursor keys: right/left and up/down with Shift
    if(usage == 0x50) return (target_t){ 0x4f, 1, FOLLOW };
    if(usage == 0x51) return (target_t){ 0x52, 1, FOLLOW };
    if(usage == 0x2b) return none;                    // no Tab, the core has ^ there
  }

  const keycap_t *k = layout == ACORN_KEYS_A500 ? caps_a500 : (mode & KEYS_PC_US) ? caps_us : caps_uk;
  while(k->usage && k->usage != usage) k++;
  if(!k->usage) return t;

  char sym = k->sym[(phys & M_SHIFT) != 0];
  const place_t *p = machine == ACORN_ELECTRON ? places_electron : machine == ACORN_ATOM ? places_atom : places_bbc;
  while(p->sym && p->sym != sym) p++;
  return p->sym ? p->t : none;                        // none: this machine doesn't have the symbol
}

// two keys can be the same one on the Acorn (' and 7 on a Beeb)
static bool core_key_down(uint8_t usage) {
  for(int i = 0; i < n_held; i++)
    if(held[i].t.usage == usage) return true;
  return false;
}

static void press(uint8_t layout, uint8_t usage, target_t t) {
  if(t.usage == U_NONE || n_held == (int)(sizeof(held) / sizeof(held[0]))) return;
  if(core_key_down(t.usage)) send(t.usage, false, false);    // press it again
  set_modifiers(&t);
  send(t.usage, false, true);
  held[n_held].usage = usage;
  held[n_held].layout = layout;
  held[n_held++].t = t;
}

static void release(uint8_t layout, uint8_t usage) {
  for(int i = 0; i < n_held; i++)
    if(held[i].usage == usage && held[i].layout == layout) {
      uint8_t code = held[i].t.usage;
      n_held--;
      memmove(&held[i], &held[i + 1], (size_t)(n_held - i) * sizeof(held[0]));
      if(!core_key_down(code)) send(code, false, false);
      update_modifiers();
      return;
    }
}

void acorn_keys_release_all(void) {
  while(n_held) release(held[n_held - 1].layout, held[n_held - 1].usage);
  alt(2, false);
  alt(6, false);
  phys = caps_ctrl = 0;
  as_ctrl = false;
  update_modifiers();
}

// the A500's Caps Lock: its light came on or went off
static void caps_tap(bool down) {
  static TickType_t last;
  TickType_t now = xTaskGetTickCount();
  bool same = !down && now - last < pdMS_TO_TICKS(100);    // the adapter can be set to send both at once: that is one press
  last = now;
  if(same || core_key_down(U_CAPS)) return;
  send(U_CAPS, false, true);
  vTaskDelay(pdMS_TO_TICKS(50));      // the Acorns read their keys every 10 to 20 ms
  send(U_CAPS, false, false);
}

// Ctrl, left Alt and left Amiga of the A500 keyboard in games mode; true: done
static bool games_modifier(uint8_t layout, uint8_t code, uint8_t bit, bool down) {
  bool ctrl_key = bit == (machine == ACORN_ATOM ? M_LGUI : M_LALT);
  if(down) {
    if(layout != ACORN_KEYS_A500 || !(mode & KEYS_POSITIONS)) return false;
    if(bit & M_CTRL) {
      caps_ctrl |= bit;
      press(layout, (uint8_t)(0xe0 + code), (target_t){ U_CAPS, FOLLOW, FOLLOW });
      return true;
    }
    if(!ctrl_key) return false;
    as_ctrl = true;
  } else {                            // by what it was pressed as: the mode can have changed since
    if(caps_ctrl & bit) {
      caps_ctrl &= (uint8_t)~bit;
      release(layout, (uint8_t)(0xe0 + code));
      return true;
    }
    if(!ctrl_key || !as_ctrl) return false;
    as_ctrl = false;
  }
  update_modifiers();
  return true;
}

void acorn_key(uint8_t layout, uint8_t code, bool mod, bool down) {
  if(mod) {
    uint8_t bit = (uint8_t)(1 << code);
    if(down == ((phys & bit) != 0)) return;
    phys ^= bit;
    if(games_modifier(layout, code, bit, down)) return;
    if(bit & (M_SHIFT | M_CTRL)) update_modifiers();
    else if(bit & (M_LGUI | M_RGUI)) {                // left Amiga = Copy, as Help with Shift or Ctrl is the menu
      if(layout != ACORN_KEYS_A500 || bit == M_RGUI) return;
      target_t t = { U_COPY, FOLLOW, FOLLOW };
      if(down) press(layout, (uint8_t)(0xe0 + code), t); else release(layout, (uint8_t)(0xe0 + code));
    } else alt(code, down);
    return;
  }
  if(code == U_CAPS && layout == ACORN_KEYS_A500) { caps_tap(down); return; }
  if(!down) { release(layout, code); return; }
  if(code == 0x0e && (phys & M_CTRL) && (phys & M_RALT)) {    // Ctrl + right Alt + K, done by the menu's task
    menu_notify(MENU_EVENT_ACORN_KEYS);
    return;
  }
  target_t t = translate(layout, code);
  if(t.usage == U_BREAK && caps_ctrl) {               // Ctrl + Break stays that: Ctrl is Ctrl again until it is let go
    for(uint8_t c = 0; c < 8; c++)
      if(caps_ctrl & (1 << c)) release(layout, (uint8_t)(0xe0 + c));
    caps_ctrl = 0;
  }
  press(layout, code, t);
}

/* ---------------- typing for the Pico itself (acorn_disks.c) ---------------- */

bool acorn_keys_place(char c, uint8_t *usage, bool *shift) {
  if(c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
  if(c >= 'A' && c <= 'Z') { *usage = (uint8_t)(0x04 + c - 'A'); *shift = false; return true; }
  if(c == ' ')  { *usage = 0x2c; *shift = false; return true; }
  if(c == '\r') { *usage = 0x28; *shift = false; return true; }
  const place_t *p = machine == ACORN_ELECTRON ? places_electron : machine == ACORN_ATOM ? places_atom : places_bbc;
  while(p->sym && p->sym != c) p++;
  if(!p->sym || p->t.ctrl == 1) return false;
  *usage = p->t.usage;
  *shift = p->t.shift == 1;
  return true;
}

/* ---------------- changing the mode ---------------- */

// the menu shows what is in use
static void show(void) {
  menu_set_value('K', mode & KEYS_POSITIONS ? 1 : 0);
  menu_set_value('U', mode & KEYS_PC_US ? 1 : 0);
}

static bool change(uint8_t m) {
  mode = m;                 // keys that are down keep what they were sent as
  show();
  return acorn_keys_set(m);
}

// from the menu's K and U (acorn_save_settings keeps it in the flash)
uint8_t acorn_keys_from_menu(int k, int u) {
  mode = (uint8_t)((mode & ~(KEYS_POSITIONS | KEYS_PC_US)) | (k ? KEYS_POSITIONS : 0) | (u ? KEYS_PC_US : 0));
  return mode;
}

const char *acorn_keys_toggle(void) {
  change(mode ^ KEYS_POSITIONS);
  return mode & KEYS_POSITIONS ? "Games: keys by position" : "Typing: keys as printed";
}

// shell: keyboard [labels|positions|uk|us]
void acorn_keys_cmd(const char *arg, char *out, int size) {
  uint8_t m = mode;
  if(!strcasecmp(arg, "labels"))         m &= (uint8_t)~KEYS_POSITIONS;
  else if(!strcasecmp(arg, "positions")) m |= KEYS_POSITIONS;
  else if(!strcasecmp(arg, "uk"))        m &= (uint8_t)~KEYS_PC_US;
  else if(!strcasecmp(arg, "us"))        m |= KEYS_PC_US;
  else if(arg[0]) {
    snprintf(out, size, "usage: keyboard [labels|positions|uk|us]\r\n");
    return;
  }
  bool ok = m == mode || change(m);
  snprintf(out, size, "%skeys by: %s\r\nPC keyboard: %s\r\n", ok ? "" : "ERROR: not saved\r\n",
           mode & KEYS_POSITIONS ? "positions" : "labels", mode & KEYS_PC_US ? "us" : "uk");
}
