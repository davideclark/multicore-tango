/* hid.h */

#ifndef _HID_H
#define _HID_H

#include <stdbool.h>
#include "hidparser.h"

struct hid_kbd_state_S {
  unsigned char last_report[8];
  uint8_t modifiers;
  uint8_t keys[32];
  uint8_t layout;      // acorn-tango: which keyboard this is (rp2040/acorn.h), 0 = PC
};

struct hid_mouse_state_S {
};

#define NO_JOYSTICK     255

struct hid_joystick_state_S {
  unsigned char last_state;
  unsigned char js_index;
  int last_state_x;
  int last_state_y;
  unsigned char last_state_btn_extra;
};

struct hid_consumer_state_S {
  uint32_t last_state;
};

typedef union {
  struct hid_kbd_state_S kbd;
  struct hid_mouse_state_S mouse;
  struct hid_joystick_state_S joystick;  
  struct hid_consumer_state_S consumer;  
} hid_state_t;

void hid_parse(const hid_report_t *report, hid_state_t *state, uint8_t const* data, uint16_t len);

void kbd_parse_usage_state(struct hid_kbd_state_S *state, uint8_t modifiers,
                           const uint8_t keys[32]);
void kbd_parse(const hid_report_t *report, struct hid_kbd_state_S *state, const unsigned char *buffer, int nbytes);
void mouse_parse(const hid_report_t *report, struct hid_mouse_state_S *state, const unsigned char *buffer, int nbytes);
void joystick_parse(const hid_report_t *report, struct hid_joystick_state_S *state, const unsigned char *buffer, int nbytes);

void hid_handle_event(void);

uint8_t hid_allocate_joystick(void);
void hid_release_joystick(uint8_t idx);

// keys from the shell ("key" command): USB HID usage codes, 0xe0-0xe7 = the modifiers; -1 if not a key
#define HID_KEY_DOWN 0
#define HID_KEY_UP   1
#define HID_KEY_TAP  2
int hid_key(uint8_t usage, int action);
int hid_key_release_all(void);   // lifts every held key, returns how many

// the Amiga joystick index (0 = port 2, 1 = port 1) a pad has, claiming a free one if joy shows it in use;
// NO_JOYSTICK if it has none (yet)
uint8_t hid_joystick_port(uint8_t js_index, uint8_t joy);

// the same pad on two links (a PS4 pad on the cable and Bluetooth): "from" stops counting, "to" counts and gets
// the Amiga port "from" had
void hid_joystick_handover(uint8_t from, uint8_t to);

// the pad button that opens the menu ([MENU] GAMEPAD_TRIGGER: 0-3 in joy's upper bits, 4-11 in btn_extra), -1 = none
int hid_gamepad_trigger(void);

#endif // _HID_H
