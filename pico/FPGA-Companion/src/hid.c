// hid.c

#include "hid.h"
#ifdef ACORN_TANGO
#include "acorn.h"
#endif
#include "debug.h"
#include "sysctrl.h"
#include "osd.h"
#include "menu.h"

#include "inifile.h"
#include "mcu_hw.h"

#include <string.h>  // for memcpy
#include <stdlib.h>  // for abs
#include "usb_controller_maps.h"
#include "ps2helper.h"

#include "hid2latin1.h"
#include "padmap.h"

#ifdef ESP_PLATFORM
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#else
#include <FreeRTOS.h>
#include <task.h>
#endif
#ifdef ESP_PLATFORM
#include <freertos/queue.h>
#else
#include <queue.h>
#endif

static void padmouse_release(uint8_t js_index);
static void port_release(uint8_t js_index);

// keep a map of joysticks to be able to report
// them individually
static uint8_t joystick_map = 0;
// pads whose input does not count (the Bluetooth copy of a PS4 pad on the cable, hid_joystick_handover())
static volatile uint8_t joystick_muted = 0;

uint8_t hid_allocate_joystick(void) {
  uint8_t idx;
  for(idx=0;joystick_map & (1<<idx);idx++);
  joystick_map |= (1<<idx);
  usb_debugf("Allocating joystick %d (map = %02x)", idx, joystick_map);
  return idx;
}

void hid_release_joystick(uint8_t idx) {
  joystick_map &= ~(1<<idx);
  joystick_muted &= ~(1<<idx);
  usb_debugf("Releasing joystick %d (map = %02x)", idx, joystick_map);
  padmouse_release(idx);
  padmap_pad_release(idx);   // keys a mapped button held
  port_release(idx);
}

static void key_out(__attribute__((unused)) const struct hid_kbd_state_S *state, uint8_t code, uint8_t mod, bool down) {
#ifdef ACORN_TANGO
  if(acorn_core()) { acorn_key(state->layout, code, mod, down); return; }
#endif
  if(down) kbd_tx_hid_ps2_make(code, mod);
  else     kbd_tx_hid_ps2_break(code, mod);
}

void kbd_parse_usage_state(struct hid_kbd_state_S *state, uint8_t modifiers,
                           const uint8_t keys[32])
{
#ifdef ACORN_TANGO
  // nothing stays down behind the menu
  if(osd_is_visible() && acorn_core()) acorn_keys_release_all();
#endif
  if (modifiers != state->modifiers && !osd_is_visible()) {
    for (int bit = 0; bit < 8; bit++) {
      if ((state->modifiers & (1U << bit)) && !(modifiers & (1U << bit)))
        key_out(state, bit, 1, false);
      if (!(state->modifiers & (1U << bit)) && (modifiers & (1U << bit)))
        key_out(state, bit, 1, true);
    }
  }

  for (uint16_t usage = 4; usage <= UINT8_MAX; usage++) {
    if (usage >= 0xe0 && usage <= 0xe7)
      continue;

    bool was_pressed = (state->keys[usage / 8] & (1U << (usage % 8))) != 0;
    bool is_pressed = (keys[usage / 8] & (1U << (usage % 8))) != 0;
    if (was_pressed == is_pressed)
      continue;

    // determine menu hotkey
    int hotkey = inifile_config_get_int("menu", "hotkey", 0x45); // default is f12

    // make sure hotkey is f12 if anything fails
    if(!hotkey) hotkey = 0x45;
    
    if (!is_pressed) {
      if (!osd_is_visible()) {
        if (usage != hotkey)
          key_out(state, (uint8_t)usage, 0, false);
      } else {
        menu_notify(MENU_EVENT_KEY_RELEASE);
      }
      continue;
    }

    unsigned long msg = 0;
    if (usage == hotkey) {
      msg = (modifiers & 0x22) ? MENU_EVENT_SYSTEM : MENU_EVENT_TOGGLE;
    } else if (osd_is_visible() && usage == 0x29) {
      msg = MENU_EVENT_BACK;
    } else {
      if (!osd_is_visible()) {
        key_out(state, (uint8_t)usage, 0, true);
      } else {
        if (usage == 0x51) msg = MENU_EVENT_DOWN;
        if (usage == 0x52) msg = MENU_EVENT_UP;
        if (usage == 0x4e) msg = MENU_EVENT_PGDOWN;
        if (usage == 0x4b) msg = MENU_EVENT_PGUP;
        if (usage == 0x2c || usage == 0x28) msg = MENU_EVENT_SELECT;
        hid_process_latin1(modifiers, (uint8_t)usage);
      }
    }

    if (msg)
      menu_notify(msg);
  }

  state->modifiers = modifiers;
  memcpy(state->keys, keys, sizeof(state->keys));
  memset(state->last_report, 0, sizeof(state->last_report));
  state->last_report[0] = modifiers;
  int slot = 2;
  for (uint16_t usage = 4; usage <= UINT8_MAX && slot < 8; usage++) {
    if (usage >= 0xe0 && usage <= 0xe7)
      continue;
    if (keys[usage / 8] & (1U << (usage % 8)))
      state->last_report[slot++] = (uint8_t)usage;
  }
}

void kbd_parse(__attribute__((unused)) const hid_report_t *report,
               struct hid_kbd_state_S *state,
               const unsigned char *buffer, int nbytes)
{
  uint8_t keys[32] = { 0 };
  uint8_t modifiers;

  if (nbytes != 8)
    return;

  modifiers = buffer[0];
  for (int i = 2; i < 8; i++) {
    uint8_t usage = buffer[i];
    if (usage >= 1 && usage <= 3)
      return;
    if (usage >= 0xe0 && usage <= 0xe7)
      modifiers |= (uint8_t)(1U << (usage - 0xe0));
    else if (usage > 3)
      keys[usage / 8] |= (uint8_t)(1U << (usage % 8));
  }

  kbd_parse_usage_state(state, modifiers, keys);
}

// collect bits from byte stream and assemble them into a signed word
static uint16_t collect_bits(const uint8_t *p, uint16_t offset, uint8_t size, bool is_signed) {
  // mask unused bits of first byte
  uint8_t mask = 0xff << (offset&7);
  uint8_t byte = offset/8;
  uint8_t bits = size;
  uint8_t shift = offset&7;

  // usb_debugf("0 m:%x by:%d bi=%d sh=%d ->", mask, byte, bits, shift);
  uint16_t rval = (p[byte++] & mask) >> shift;
  mask = 0xff;
  shift = 8-shift;
  bits -= shift;

  // first byte already contained more bits than we need
  if(shift > size) {
    // mask unused bits
    rval &= (1<<size)-1;
  } else {
    // further bytes if required
    while(bits) {
      mask = (bits<8)?(0xff>>(8-bits)):0xff;
      rval += (p[byte++] & mask) << shift;
      shift += 8;
      bits -= (bits>8)?8:bits;
    }
  }

  if(is_signed) {
    // do sign expansion
    uint16_t sign_bit = 1<<(size-1);
    if(rval & sign_bit) {
      while(sign_bit) {
	rval |= sign_bit;
	sign_bit <<= 1;
      }
    }
  }

  return rval;
}

void mouse_parse(const hid_report_t *report, __attribute__((unused)) struct hid_mouse_state_S *state,
		 const unsigned char *buffer, int nbytes) {
  // we expect at least three bytes:
  if(nbytes < 3) return;

  // collect info about at least two axes, third is optional scroll wheel
  int a[3] = { 0,0,0 };
  for(int i=0;i<3;i++) {
    if(report->joystick_mouse.axis[i].size) {
      bool is_signed = report->joystick_mouse.axis[i].logical.min >
	report->joystick_mouse.axis[i].logical.max;

      a[i] = collect_bits(buffer, report->joystick_mouse.axis[i].offset,
			  report->joystick_mouse.axis[i].size, is_signed);
    }
  }

  // ... and at least two buttons
  uint8_t btns = 0;
  for(int i=0;i<3;i++)
    if(buffer[report->joystick_mouse.button[i].byte_offset] &
       report->joystick_mouse.button[i].bitmask)
      btns |= (1<<i);

  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(SPI_TARGET_HID);
  mcu_hw_spi_tx_u08(SPI_HID_MOUSE);
  mcu_hw_spi_tx_u08(btns);
  mcu_hw_spi_tx_u08(a[0]);
  mcu_hw_spi_tx_u08(a[1]);
  if(report->joystick_mouse.axis[2].size)
    mcu_hw_spi_tx_u08(a[2]);
  mcu_hw_spi_end();
}

/* ------------------------------------------------------------------------------------------------------
   Amiga ports by first use (amiga-tango): a pad gets no port until it is used (a button, or the stick/d-pad
   past the digital threshold, so an idle stick's wobble does not count); the first pad used gets port 2
   (joystick index 0), the next port 1 (index 1). The press that claims a port is sent at once. When a pad
   goes, its port is cleared, and a pad in port 1 moves up to port 2 if that was the one freed. Before this,
   pads had the ports in the order they connected: a wired pad lying idle (USB comes up first) had port 2 and
   the Bluetooth pad in hand was in the mouse port (2026-11-08).
   ------------------------------------------------------------------------------------------------------ */
static volatile uint8_t port_owner[2] = { NO_JOYSTICK, NO_JOYSTICK };

static void port_send(uint8_t port, uint8_t joy, uint8_t ax, uint8_t ay, uint8_t btn_extra) {
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(SPI_TARGET_HID);
  mcu_hw_spi_tx_u08(SPI_HID_JOYSTICK);
  mcu_hw_spi_tx_u08(port);
  mcu_hw_spi_tx_u08(joy);
  mcu_hw_spi_tx_u08(ax);
  mcu_hw_spi_tx_u08(ay);
  mcu_hw_spi_tx_u08(btn_extra);
  mcu_hw_spi_end();
}

uint8_t hid_joystick_port(uint8_t js_index, uint8_t joy) {
  uint8_t port = NO_JOYSTICK;
  bool claimed = false;
  taskENTER_CRITICAL();
  if(js_index < 8 && (joystick_muted & (1 << js_index))) {   // the same pad counts on its other link
    taskEXIT_CRITICAL();
    return NO_JOYSTICK;
  }
  for(uint8_t p = 0; p < 2; p++)
    if(port_owner[p] == js_index) port = p;
  if(port == NO_JOYSTICK && joy)
    for(uint8_t p = 0; p < 2; p++)
      if(port_owner[p] == NO_JOYSTICK) {
        port_owner[p] = js_index;
        port = p;
        claimed = true;
        break;
      }
  taskEXIT_CRITICAL();
  if(claimed) usb_debugf("joystick %d takes Amiga port %d", js_index, port == 0 ? 2 : 1);
  return port;
}

/* One PS4 pad on the cable and on Bluetooth at once (amiga-tango, 2026-12-19, docs/pad-cable-and-bluetooth-spec-
   2026-12-19.md): the cable wins. "from" is the copy that stops counting (muted), "to" the one that takes over; the
   Amiga port "from" held goes to "to" as it is, so the other player's pad does not move. Nothing stays held. */
void hid_joystick_handover(uint8_t from, uint8_t to) {
  int port = -1;
  taskENTER_CRITICAL();
  if(from < 8) joystick_muted |= (1 << from);
  if(to < 8) joystick_muted &= ~(1 << to);
  bool to_has = port_owner[0] == to || port_owner[1] == to;
  for(int p = 0; p < 2; p++)
    if(port_owner[p] == from) {
      port_owner[p] = to_has ? NO_JOYSTICK : to;   // "to" with a port already: keeps its own, this one is freed
      port = p;
    }
  taskEXIT_CRITICAL();
  padmouse_release(from);
  padmap_pad_release(from);
  if(port < 0) {
    usb_debugf("joystick %d hands over to joystick %d (no Amiga port held)", from, to);
    return;
  }
  usb_debugf("joystick %d hands Amiga port %d over to joystick %d", from, port == 0 ? 2 : 1, to);
  port_send((uint8_t)port, 0, 0x80, 0x80, 0);
}

static void port_release(uint8_t js_index) {
  int freed = -1;
  bool moved = false;
  taskENTER_CRITICAL();
  for(int p = 0; p < 2; p++)
    if(port_owner[p] == js_index) {
      port_owner[p] = NO_JOYSTICK;
      freed = p;
    }
  if(freed == 0 && port_owner[1] != NO_JOYSTICK) {   // the one left moves up to the joystick port
    port_owner[0] = port_owner[1];
    port_owner[1] = NO_JOYSTICK;
    moved = true;
  }
  taskEXIT_CRITICAL();
  if(freed < 0) return;
  usb_debugf("joystick %d leaves Amiga port %d%s", js_index, freed == 0 ? 2 : 1, moved ? ", the other pad moves to port 2" : "");
  port_send((uint8_t)freed, 0, 0x80, 0x80, 0);   // nothing stays held
  if(moved) port_send(1, 0, 0x80, 0x80, 0);
}

// a report is logged only when a button or direction changes or a stick moves by more than
// JOY_LOG_JITTER: a pad whose stick wobbles by one step (seen: X 81/82 at rest) sends reports
// all the time, and a line for each one kept the MCU and the telnet console busy (amiga-tango)
#define JOY_LOG_JITTER 2
#define JOY_LOG_PADS   8

static bool joystick_log_wanted(uint8_t index, uint8_t joy, uint8_t ax, uint8_t ay, uint8_t btn_extra) {
  static uint8_t last[JOY_LOG_PADS][4];
  static bool seen[JOY_LOG_PADS];
  if(index >= JOY_LOG_PADS) return true;
  uint8_t *l = last[index];
  bool moved = abs((int)ax - l[2]) > JOY_LOG_JITTER || abs((int)ay - l[3]) > JOY_LOG_JITTER;
  if(seen[index] && joy == l[0] && btn_extra == l[1] && !moved) return false;
  seen[index] = true;
  l[0] = joy; l[1] = btn_extra; l[2] = ax; l[3] = ay;
  return true;
}

int hid_gamepad_trigger(void) {
  if(inifile_config_has("menu", "gamepad_trigger")) return inifile_config_get_int("menu", "gamepad_trigger", 0);
#ifdef ACORN_TANGO
  // the Pico can't read the card on an Acorn: Options (Start), as amiga-tango's ini sets it
  if(acorn_core()) return 7;
#endif
  return -1;
}

static void joystick_push(uint8_t index, uint8_t joy, uint8_t ax, uint8_t ay, uint8_t btn_extra, uint8_t dirs) {
  if(joystick_log_wanted(index, joy, ax, ay, btn_extra))
    usb_debugf("JOY%d: D %02x X %02x Y %02x EB %02x", index, joy, ax, ay, btn_extra);

  // check if there's a gamepad menu button enabled in the config
  int btn = hid_gamepad_trigger();
  if(btn >= 0) {

    // buttons 0..3 are encoded in the upper bits of 'joy', further
    // 8 buttons are in btn_extra

    static bool last_detected = false;
    bool detected = false;
    if(btn < 4) {
      if(joy & (1<<(btn+4)))
	detected = true;
    } else if(btn < 12) {
      if(btn_extra & (1<<(btn-4)))
	detected = true;
    }

    if(detected && !last_detected) {
      usb_debugf("menu trigger pressed");
      menu_notify(MENU_EVENT_TOGGLE);
    }

    last_detected = detected;
  }

  if(osd_is_visible()) {
    // if OSD is visible, then process events locally
    padmap_pad_release(index);   // no mapped key stays held behind the menu
    menu_joystick_state(joy);
  } else {
    // the Amiga port this pad has, by first use; a press of a mapped extra button (L2, Share ...) claims one too
    uint8_t port = hid_joystick_port(index, joy | (padmap_claims(btn_extra) ? 0x01 : 0));
    if(port != NO_JOYSTICK) {
      padmap_apply(index, port, &joy, &btn_extra, dirs);   // per-game mapping (padmap.c): keys out, joystick actions in
      port_send(port, joy, ax, ay, btn_extra);
    }
  }
}

/* ------------------------------------------------------------------------------------------------------
   Pad as mouse (amiga-tango): the right stick of a mapped gamepad moves the Amiga mouse, L1 is the left
   and R1 the right mouse button. The core ignores the right stick and the shoulder buttons, so this is
   always on. Pad reports are only passed on when they change (a stick held still sends nothing new), so
   the moves come from a 50 Hz task working on the last stick state. One pad at a time drives the mouse:
   the first that is moved or has a button down, until it is centred with the buttons up again.
   ------------------------------------------------------------------------------------------------------ */
#define PADMOUSE_DEAD   20      // stick dead zone around the centre (DS4 sticks rest within about +-10)
#define PADMOUSE_DIV  1500      // speed: (deflection - dead zone)^2 / DIV counts per 20 ms, ~7.8 at full tilt
#define PADMOUSE_NONE 0xff

static volatile uint8_t padmouse_owner = PADMOUSE_NONE;
static volatile uint8_t padmouse_rx = 0x80, padmouse_ry = 0x80, padmouse_btns = 0;
static TaskHandle_t padmouse_task_handle = NULL;

static void padmouse_release(uint8_t js_index) {
  if(padmouse_owner != js_index) return;
  padmouse_rx = padmouse_ry = 0x80;
  padmouse_btns = 0;
  padmouse_owner = PADMOUSE_NONE;
}

// one axis: stick value (0..255) -> mouse counts this tick, keeping the fraction in 1/256 counts
static int padmouse_step(int raw, int *acc) {
  int v = raw - 0x80;
  int a = (v < 0 ? -v : v) - PADMOUSE_DEAD;
  if(a <= 0) { *acc = 0; return 0; }
  int q = a * a * 256 / PADMOUSE_DIV;
  *acc += (v < 0) ? -q : q;
  int d = *acc / 256;              // whole counts, the rest stays for the next tick
  *acc -= d * 256;
  if(d > 127) d = 127;
  if(d < -127) d = -127;
  return d;
}

static void padmouse_task(__attribute__((unused)) void *p) {
  int accx = 0, accy = 0;
  uint8_t sent_btns = 0;


  for(;;) {
    vTaskDelay(pdMS_TO_TICKS(20));   // vTaskDelayUntil is not enabled in this FreeRTOS config

    int dx = padmouse_step(padmouse_rx, &accx);
    int dy = padmouse_step(padmouse_ry, &accy);
    uint8_t btns = padmouse_btns;
    if(!dx && !dy && btns == sent_btns) continue;
    if(osd_is_visible()) continue;   // the OSD is driven by the pad itself, don't move the mouse behind it

    sent_btns = btns;
    mcu_hw_spi_begin();
    mcu_hw_spi_tx_u08(SPI_TARGET_HID);
    mcu_hw_spi_tx_u08(SPI_HID_MOUSE);
    mcu_hw_spi_tx_u08(btns);
    mcu_hw_spi_tx_u08((uint8_t)dx);
    mcu_hw_spi_tx_u08((uint8_t)dy);
    mcu_hw_spi_end();
  }
}

// called with every report of a mapped gamepad, changed or not
static void padmouse_update(uint8_t js_index, uint8_t rx, uint8_t ry, uint8_t btns) {
  bool active = btns ||
    rx < 0x80 - PADMOUSE_DEAD || rx > 0x80 + PADMOUSE_DEAD ||
    ry < 0x80 - PADMOUSE_DEAD || ry > 0x80 + PADMOUSE_DEAD;

  if(padmouse_owner == PADMOUSE_NONE) {
    if(!active) return;
    padmouse_owner = js_index;
  } else if(padmouse_owner != js_index)
    return;

  padmouse_rx = rx;
  padmouse_ry = ry;
  padmouse_btns = btns;
  if(!active) padmouse_owner = PADMOUSE_NONE;

  if(!padmouse_task_handle) {
    usb_debugf("pad mouse: starting (right stick, L1 left button, R1 right button)");
    xTaskCreate(padmouse_task, "padmouse", 256, NULL, tskIDLE_PRIORITY + 2, &padmouse_task_handle);
  }
}

void joystick_parse(const hid_report_t *report, struct hid_joystick_state_S *state,
		    const unsigned char *buffer, __attribute__((unused)) int nbytes) {
  //  usb_debugf("joystick: %d %02x %02x %02x %02x", nbytes,
  //  	 buffer[0]&0xff, buffer[1]&0xff, buffer[2]&0xff, buffer[3]&0xff);

  // collect info about the two axes
  int a[2];
  for(int i=0;i<2;i++) {
    bool is_signed = report->joystick_mouse.axis[i].logical.min >
      report->joystick_mouse.axis[i].logical.max;

    a[i] = collect_bits(buffer, report->joystick_mouse.axis[i].offset,
			report->joystick_mouse.axis[i].size, is_signed);

    // scale axis down to 8 bits if required
    if(report->joystick_mouse.axis[i].size > 8)
      a[i] >>= (report->joystick_mouse.axis[i].size - 8);
  }

  // ... and four buttons
  unsigned char joy = 0;
  for(int i=0;i<4;i++)
    if(buffer[report->joystick_mouse.button[i].byte_offset] &
       report->joystick_mouse.button[i].bitmask)
      joy |= (0x10<<i);

  // ... and the eight extra buttons
  unsigned char btn_extra = 0;
  for(int i=4;i<12;i++)
    if(buffer[report->joystick_mouse.button[i].byte_offset] &
      report->joystick_mouse.button[i].bitmask)
      btn_extra |= (1<<(i-4));

  // map directions to digital
  if(a[0] > 0xc0) joy |= 0x01;
  if(a[0] < 0x40) joy |= 0x02;
  if(a[1] > 0xc0) joy |= 0x04;
  if(a[1] < 0x40) joy |= 0x08;

  int ax = a[0];
  int ay = a[1];

// directions in 'joy'
#define DIR_RIGHT 0x01
#define DIR_LEFT 0x02
#define DIR_DOWN 0x04
#define DIR_UP 0x08

  // --------------------------------------------------------------------
  // HAT: read and map
  // --------------------------------------------------------------------

  // HAT present?
  if (report->joystick_mouse.hat.size > 0)
    {
    // give HAT a priority and clear and ignore previous axix results
    unsigned char hat_dir = 0;

    // HAT is unsigned
    int hat_raw = collect_bits(buffer,
                               report->joystick_mouse.hat.offset,
                               report->joystick_mouse.hat.size,
                               /*is_signed=*/false);

    int lmin = report->joystick_mouse.hat.logical.min;
    int lmax = report->joystick_mouse.hat.logical.max;

    int steps = (lmax >= lmin) ? (lmax - lmin + 1) : 0;
    int v = hat_raw - lmin;

    bool neutral = false;
    if (steps >= 8)
    {
      // 8-directional HAT
      if (v < 0 || v > 7)
        neutral = true;
    }
    else if (steps >= 4)
    {
      // 4-directional HAT
      if (v < 0 || v > 3)
        neutral = true;
    }
    else
    {
      neutral = true;
    }

    if (!neutral)
    {
      if (steps >= 8)
      {
        // 8-way: 0:N, 1:NE, 2:E, 3:SE, 4:S, 5:SW, 6:W, 7:NW
        switch (v)
        {
        case 0:
          hat_dir |= DIR_UP;
          break;
        case 1:
          hat_dir |= (DIR_UP | DIR_RIGHT);
          break;
        case 2:
          hat_dir |= DIR_RIGHT;
          break;
        case 3:
          hat_dir |= (DIR_DOWN | DIR_RIGHT);
          break;
        case 4:
          hat_dir |= DIR_DOWN;
          break;
        case 5:
          hat_dir |= (DIR_DOWN | DIR_LEFT);
          break;
        case 6:
          hat_dir |= DIR_LEFT;
          break;
        case 7:
          hat_dir |= (DIR_UP | DIR_LEFT);
          break;
        }
      }
      else
      {
        // 4-way: 0:N, 1:E, 2:S, 3:W
        switch (v)
        {
        case 0:
          hat_dir |= DIR_UP;
          break;
        case 1:
          hat_dir |= DIR_RIGHT;
          break;
        case 2:
          hat_dir |= DIR_DOWN;
          break;
        case 3:
          hat_dir |= DIR_LEFT;
          break;
        }
      }

      // This only erases and overwrites joy from HAT info if the
      // hat is not on neutral position. This allows to use regular
      // exis reports by default and only use hat events, if the
      // hat is actually being controlled by the user. Only problem:
      // if a gamepad reports a position != center on either the x or
      // y axis by default then the hat will not overwrite this while
      // the hat is in neutral position.
      joy &= ~(DIR_RIGHT | DIR_LEFT | DIR_DOWN | DIR_UP);
      joy |= hat_dir;
    }

    //    usb_debugf("HAT raw=%d norm=%d steps=%d dir=0x%02x%s",
    //               hat_raw, v, steps, hat_dir, neutral ? " (neutral)" : "");
  }

  if((joy != state->last_state) ||
     (ax != state->last_state_x) ||
     (ay != state->last_state_y) ||
     (btn_extra != state->last_state_btn_extra))  {
    state->last_state = joy;
    state->last_state_x = ax;
    state->last_state_y = ay;
    state->last_state_btn_extra = btn_extra;

    joystick_push(state->js_index, joy, ax, ay, btn_extra, PADMAP_DIRS_MERGED);
  }
}

void consumer_parse(const hid_report_t *report, struct hid_consumer_state_S *state,
		    const unsigned char *buffer, __attribute__((unused)) int nbytes) {
  usb_debugf("consumer: %d %02x", nbytes, buffer[0]);

  // search for button state changes
  for(int i=0;i<32;i++) {
    if(buffer[report->joystick_mouse.button[i].byte_offset] &
       report->joystick_mouse.button[i].bitmask) {
      if(!(state->last_state & (1<<i))) {
	usb_debugf("press event %d", i);
	state->last_state |= (1<<i);
	// tell menu system about this event
	menu_notify(i);
      }
    } else {
      if((state->last_state & (1<<i))) {
	usb_debugf("release event %d", i);
	state->last_state &= ~(1<<i);
	// tell menu system that key is now released
	menu_notify(MENU_EVENT_KEY_RELEASE);
      }
    }
  }
}

void rii_joy_parse(const unsigned char *buffer) {
  unsigned char b = 0;
  if(buffer[0] == 0xcd && buffer[1] == 0x00) b = 0x10;      // cd == play/pause  -> center
  if(buffer[0] == 0xe9 && buffer[1] == 0x00) b = 0x08;      // e9 == V+          -> up
  if(buffer[0] == 0xea && buffer[1] == 0x00) b = 0x04;      // ea == V-          -> down
  if(buffer[0] == 0xb6 && buffer[1] == 0x00) b = 0x02;      // b6 == skip prev   -> left
  if(buffer[0] == 0xb5 && buffer[1] == 0x00) b = 0x01;      // b5 == skip next   -> right

  usb_debugf("RII Joy: %02x %02x", 0, b);

  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(SPI_TARGET_HID);
  mcu_hw_spi_tx_u08(SPI_HID_JOYSTICK);
  mcu_hw_spi_tx_u08(0);  // Rii joystick always report as joystick 0
  mcu_hw_spi_tx_u08(b);
  mcu_hw_spi_tx_u08(0);  // analog X
  mcu_hw_spi_tx_u08(0);  // analog Y
  mcu_hw_spi_tx_u08(0);  // extra buttons
  mcu_hw_spi_end();
}

#define DIR_RIGHT 0x01
#define DIR_LEFT 0x02
#define DIR_DOWN 0x04
#define DIR_UP 0x08

#define AX_HIGH 0xC0
#define AX_LOW 0x40

static int sanitize_trigger_axis(const UsbGamepadMap *map, int axis_idx,
                                 int other_axis_idx)
{
  if (axis_idx < 0)
    return -1;

  if (axis_idx == other_axis_idx)
    return -1;

  if (axis_idx == map->axis_lx || axis_idx == map->axis_ly ||
      axis_idx == map->axis_rx || axis_idx == map->axis_ry)
    return -1;

  return axis_idx;
}

static inline bool read_button_idx(const uint8_t *buffer, const hid_report_t *report, int idx) {
  if(idx < 0) return 0;
  
  return ((buffer[report->joystick_mouse.button[idx].byte_offset] & report->joystick_mouse.button[idx].bitmask) ? 1 : 0);
}

static inline uint8_t read_axis_u8(const uint8_t *buffer, const hid_report_t *report, int idx, bool physmap) {
  if(idx < 0) return 0x80; /* neutral fallback */

  /* re-assign index as the parser may have re-ordered the axes */
  /* TODO: This prevents the data from twin gamepad from working */
  /* which is thus now blacklisted in rp2040/mcu_hw.c */
  /* but it makes the retro link SNES gamepad work */
  if(physmap) {
    idx = report->joystick_mouse.axis[idx].index;
    if(idx < 0) return 0x80; /* neutral fallback */
  }
    
  bool is_signed = report->joystick_mouse.axis[idx].logical.min >
    report->joystick_mouse.axis[idx].logical.max;
  int tmp = (int)collect_bits(buffer,
			      report->joystick_mouse.axis[idx].offset,
			      report->joystick_mouse.axis[idx].size,
			      is_signed);
  if(tmp < 0)   tmp = 0;
  if(tmp > 255) tmp = 255;
  return (uint8_t)tmp;
}

static inline uint8_t read_hat_dir(const uint8_t *buffer, const hid_report_t *report) {
  uint8_t retval = 0;

  if (report->joystick_mouse.hat.size <= 0)
    return retval;

  int hat_raw = (int)collect_bits(buffer,
				  report->joystick_mouse.hat.offset,
				  report->joystick_mouse.hat.size,
				  /*is_signed=*/false);
  
  int lmin = report->joystick_mouse.hat.logical.min;
  int lmax = report->joystick_mouse.hat.logical.max;
  int steps = (lmax >= lmin) ? (lmax - lmin + 1) : 0;
  int v = hat_raw - lmin;

  int neutral = 0;
  if (steps >= 8)
    neutral = (v < 0 || v > 7);
  else if (steps >= 4)
    neutral = (v < 0 || v > 3);
  else
    neutral = 1;
  
  if (!neutral) {
    if (steps >= 8) {
      switch (v) {
      case 0:
	retval |= DIR_UP;
	break;
      case 1:
	retval |= (DIR_UP | DIR_RIGHT);
	break;
      case 2:
	retval |= DIR_RIGHT;
	break;
      case 3:
	retval |= (DIR_RIGHT | DIR_DOWN);
	break;
      case 4:
	retval |= DIR_DOWN;
	break;
      case 5:
	retval |= (DIR_DOWN | DIR_LEFT);
	break;
      case 6:
	retval |= DIR_LEFT;
	break;
      case 7:
	retval |= (DIR_LEFT | DIR_UP);
	break;
      }
    } else {
      switch (v & 3) {
      case 0:
	retval |= DIR_UP;
	break;
      case 1:
	retval |= DIR_RIGHT;
	break;
      case 2:
	retval |= DIR_DOWN;
	break;
      case 3:
	retval |= DIR_LEFT;
	break;
      }
    }
  }
  return retval;
}

void parse_with_sdl_mapping(const hid_report_t *report,
                            struct hid_joystick_state_S *state,
                            const unsigned char *buffer, int nbytes,
                            const UsbGamepadMap *map)
{
  (void)nbytes;

  // hexdump(buffer, nbytes);

  unsigned char joy = 0;
  if (read_button_idx(buffer, report, map->btn_a))
    joy |= 0x10;
  if (read_button_idx(buffer, report, map->btn_b))
    joy |= 0x20;
  if (read_button_idx(buffer, report, map->btn_x))
    joy |= 0x40;
  if (read_button_idx(buffer, report, map->btn_y))
    joy |= 0x80;

  unsigned char dpad = 0;

  // parse directions from a button based configuration
  if (map->btn_dpad_up >= 0 || map->btn_dpad_right >= 0 ||
      map->btn_dpad_down >= 0 || map->btn_dpad_left >= 0)
  {
    if (read_button_idx(buffer, report, map->btn_dpad_up))
      dpad |= DIR_UP;
    if (read_button_idx(buffer, report, map->btn_dpad_right))
      dpad |= DIR_RIGHT;
    if (read_button_idx(buffer, report, map->btn_dpad_down))
      dpad |= DIR_DOWN;
    if (read_button_idx(buffer, report, map->btn_dpad_left))
      dpad |= DIR_LEFT;
  }

  // otherwise parse directions from a hat
  if (dpad == 0 && map->dpad_hat >= 0 && report->joystick_mouse.hat.size > 0)
    dpad = read_hat_dir(buffer, report);

  // otherwise parse dpad axes
  if (dpad == 0 && map->dpad_axis_up>=0 && map->dpad_axis_left>=0)
  {
    /* TODO: It seems only this needs the mapping to the physical index */
    uint8_t dpup_raw = read_axis_u8(buffer, report, map->dpad_axis_up, true);
    uint8_t dpleft_raw = read_axis_u8(buffer, report, map->dpad_axis_left, true);
    if (dpleft_raw > AX_HIGH)
      dpad |= DIR_RIGHT;
    if (dpleft_raw < AX_LOW)
      dpad |= DIR_LEFT;
    if (dpup_raw > AX_HIGH)
      dpad |= DIR_DOWN;
    if (dpup_raw < AX_LOW)
      dpad |= DIR_UP;
  }

  // amiga-tango: the D-pad's and the left stick's own directions, for the per-game mapping (padmap.c), which can
  // map them apart; what goes to the Amiga when nothing is mapped stays upstream's (the stick only if the D-pad is centred)
  uint8_t split_dirs = dpad;
  {
    uint8_t sx = read_axis_u8(buffer, report, map->axis_lx, false);
    uint8_t sy = read_axis_u8(buffer, report, map->axis_ly, false);
    split_dirs |= (uint8_t)(((sx > AX_HIGH) ? DIR_RIGHT : 0) | ((sx < AX_LOW) ? DIR_LEFT : 0) |
                            ((sy > AX_HIGH) ? DIR_DOWN : 0) | ((sy < AX_LOW) ? DIR_UP : 0)) << 4;
  }

  // otherwise parse directions from analogue axes
  if (dpad == 0)
    {
      uint8_t lx_raw = read_axis_u8(buffer, report, map->axis_lx, false);
      uint8_t ly_raw = read_axis_u8(buffer, report, map->axis_ly, false);
    if (lx_raw > AX_HIGH)
      dpad |= DIR_RIGHT;
    if (lx_raw < AX_LOW)
      dpad |= DIR_LEFT;
    if (ly_raw > AX_HIGH)
      dpad |= DIR_DOWN;
    if (ly_raw < AX_LOW)
      dpad |= DIR_UP;
  }

  joy &= ~(DIR_RIGHT | DIR_LEFT | DIR_DOWN | DIR_UP);
  joy |= dpad;

  uint8_t ax = read_axis_u8(buffer, report, map->axis_lx, false);
  uint8_t ay = read_axis_u8(buffer, report, map->axis_ly, false);
  if (map->axis_lx_invert)
    ax = 255 - ax;
  if (map->axis_ly_invert)
    ay = 255 - ay;

  unsigned char btn_extra = 0;
  int axis_lt = sanitize_trigger_axis(map, map->axis_lt, map->axis_rt);
  int axis_rt = sanitize_trigger_axis(map, map->axis_rt, map->axis_lt);

  if (read_button_idx(buffer, report, map->btn_leftshoulder))
    btn_extra |= 0x01;
  if (read_button_idx(buffer, report, map->btn_rightshoulder))
    btn_extra |= 0x02;
  if (read_button_idx(buffer, report, map->btn_back))
    btn_extra |= 0x04;
  if (read_button_idx(buffer, report, map->btn_start))
    btn_extra |= 0x08;

  if (axis_lt >= 0) {
    uint8_t lt = read_axis_u8(buffer, report, axis_lt, false);
    if (map->axis_lt_invert)
      lt = 255 - lt;
    if (lt > 0x80)
      btn_extra |= 0x10;
  }
  if (axis_rt >= 0) {
    uint8_t rt = read_axis_u8(buffer, report, axis_rt, false);
    if (map->axis_rt_invert)
      rt = 255 - rt;
    if (rt > 0x80)
      btn_extra |= 0x20;
  }

  if (read_button_idx(buffer, report, map->btn_leftstick))
    btn_extra |= 0x40;
  if (read_button_idx(buffer, report, map->btn_rightstick))
    btn_extra |= 0x80;

  // pad as mouse: right stick, L1 = left button (bit 0), R1 = right button (bit 1)
  if (map->axis_rx >= 0 && map->axis_ry >= 0) {
    uint8_t rx = read_axis_u8(buffer, report, map->axis_rx, false);
    uint8_t ry = read_axis_u8(buffer, report, map->axis_ry, false);
    if (map->axis_rx_invert)
      rx = 255 - rx;
    if (map->axis_ry_invert)
      ry = 255 - ry;
    uint8_t mbtns = (read_button_idx(buffer, report, map->btn_leftshoulder)  ? 0x01 : 0) |
                    (read_button_idx(buffer, report, map->btn_rightshoulder) ? 0x02 : 0);
    padmouse_update(state->js_index, rx, ry, padmap_mouse_buttons(state->js_index, mbtns));   // a mapped L1/R1 is no mouse button
  }

  static uint8_t last_split_dirs[8];     // amiga-tango: D-pad up while the stick is up changes no merged bit
  uint8_t js = state->js_index & 7;
  if ((joy != state->last_state) ||
      (ax != state->last_state_x) ||
      (ay != state->last_state_y) ||
      (btn_extra != state->last_state_btn_extra) ||
      (split_dirs != last_split_dirs[js]))
  {
    state->last_state = joy;
    state->last_state_x = ax;
    state->last_state_y = ay;
    state->last_state_btn_extra = btn_extra;
    last_split_dirs[js] = split_dirs;

    joystick_push(state->js_index, joy, ax, ay, btn_extra, split_dirs);
  }
}

void hid_parse(const hid_report_t *report, hid_state_t *state, uint8_t const* data, uint16_t len) {
  //  usb_debugf("hid parse %d, expect %d", len, report->report_size);
  if(!len) return;

  // hexdump((void*)data, len);

  // the following is a hack for the Rii keyboard/touch combos to use the
  // left top multimedia pad as a joystick. These special keys are sent
  // via the mouse/touchpad part
  if(report->report_id_present &&
     report->type == REPORT_TYPE_MOUSE &&
     len == 3 &&
     data[0] != report->report_id) {
    rii_joy_parse(data+1);
    return;
  }

  // check and skip report id if present
  if(report->report_id_present && (len-1 == report->report_size)) {
    if(data[0] != report->report_id) {
      // usb_debugf("report id mismatch %d != %d, ignoring report", data[0], report->report_id);
      return;
    }

    // skip report id
    data++; len--;
  }

  if(len == report->report_size) {
    if(report->type == REPORT_TYPE_KEYBOARD)
      kbd_parse(report, &state->kbd, data, len);

    if(report->type == REPORT_TYPE_MOUSE)
      mouse_parse(report, &state->mouse, data, len);

    if(report->type == REPORT_TYPE_JOYSTICK) {
      if (report->map_found && report->map) {
        // use SDL
        parse_with_sdl_mapping(report, &state->joystick, data, len, report->map);
      }
      else {
        // fallback
	joystick_parse(report, &state->joystick, data, len);
      }
    }

    if(report->type == REPORT_TYPE_CONSUMER)
      consumer_parse(report, &state->consumer, data, len);
  }
}

// hid event triggered by FPGA
void hid_handle_event(void) {
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(SPI_TARGET_HID);
  mcu_hw_spi_tx_u08(SPI_HID_GET_DB9);
  mcu_hw_spi_tx_u08(0x00);
  uint8_t db9 = mcu_hw_spi_tx_u08(0x00);
  mcu_hw_spi_end();

  // Forward the DB9 event to the menu system
  // if the OSD is visible. It's up to the core
  // to suppress internal joystick handling while
  // the OSD is open. Mask out the second fire button
  // as the wirless cx40+ sends it wrongly while
  // no other db9 joystick seems to send it at all.
  if(osd_is_visible())
    menu_joystick_state(db9 & 0x1f);
}

/* ------------------------------------------------------------------------------------------------------
   Keys from the shell (amiga-tango): the screens' on-screen Amiga keyboard sends "key <usage> down|up|tap"
   with USB HID usage codes, as a USB keyboard would; the core turns them into Amiga keys (amiga_keymap.v:
   End = Help, Home/PageUp = keypad ( and ), 0xe0-0xe7 the modifiers incl. the Amiga keys as GUI/meta).
   Held keys are remembered so "key release" can lift them all if a release got lost on the way.
   ------------------------------------------------------------------------------------------------------ */
static uint32_t key_held[8];   // one bit per usage code 0-255

/* Keys go to the core at least KEY_GAP_MS apart. The core hands the Amiga its next key as soon as the game
   reads the last one from the CIA, not after the game's handshake as a real keyboard waits: two key events
   back to back (both flippers pressed or released in the same pad report) lost the second one in Pinball
   Dreams, every time. A real keyboard never sends two keys that close together. Found 2026-12-05. */
#define KEY_GAP_MS 20
static QueueHandle_t key_queue = NULL;

static void key_spi(uint8_t usage, bool down) {
  bool mod = usage >= 0xe0 && usage <= 0xe7;
  uint8_t code = mod ? (uint8_t)(usage - 0xe0) : usage;   // modifiers go by their bit number
  if(down) kbd_tx_hid_ps2_make(code, mod);
  else     kbd_tx_hid_ps2_break(code, mod);
}

static void key_task(__attribute__((unused)) void *p) {
  uint16_t ev;
  for(;;) {
    if(xQueueReceive(key_queue, &ev, portMAX_DELAY) != pdTRUE) continue;
    key_spi((uint8_t)ev, ev >> 8);
    vTaskDelay(pdMS_TO_TICKS(KEY_GAP_MS));   // the next key waits; a lone key goes at once
  }
}

static void key_send(uint8_t usage, bool down) {
  if(down) key_held[usage >> 5] |=  (1u << (usage & 31));   // the state callers see changes now
  else     key_held[usage >> 5] &= ~(1u << (usage & 31));
  if(!key_queue) {   // first key: start the sender (scheduler held so two tasks cannot both start one)
    vTaskSuspendAll();
    if(!key_queue) {
      key_queue = xQueueCreate(32, sizeof(uint16_t));
      if(key_queue && xTaskCreate(key_task, "keys", 256, NULL, tskIDLE_PRIORITY + 2, NULL) != pdPASS) {
        vQueueDelete(key_queue);
        key_queue = NULL;
      }
    }
    xTaskResumeAll();
  }
  uint16_t ev = (uint16_t)(usage | (down ? 0x100 : 0));
  if(!key_queue || xQueueSend(key_queue, &ev, 0) != pdTRUE)
    key_spi(usage, down);   // no queue or it is full: send now rather than lose the key
}

int hid_key(uint8_t usage, int action) {
  if(usage < 0x04 || (usage > 0x65 && (usage < 0xe0 || usage > 0xe7))) return -1;   // not a key the core knows
  bool held = key_held[usage >> 5] & (1u << (usage & 31));
  if(action == HID_KEY_DOWN) {
    if(!held) key_send(usage, true);
  } else if(action == HID_KEY_UP) {
    if(held) key_send(usage, false);
  } else {   // tap
    if(!held) key_send(usage, true);
    vTaskDelay(pdMS_TO_TICKS(50));   // the Amiga reads the keyboard far slower than USB sends; give it time to see it
    key_send(usage, false);
  }
  return 0;
}

int hid_key_release_all(void) {
  int n = 0;
  for(int u = 0; u < 256; u++)
    if(key_held[u >> 5] & (1u << (u & 31))) {
      key_send((uint8_t)u, false);
      n++;
    }
  return n;
}
