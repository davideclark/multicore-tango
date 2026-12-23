#ifndef _BLUETOOTH_H
#define _BLUETOOTH_H

void bluetooth_init(void);  // set up and power on, returns
void bluetooth_run(void);   // runs the btstack loop, never returns
void bluetooth_scan(void);
#include <stdbool.h>
bool bluetooth_running(void);   // the radio is up

#include <stdbool.h>
#include <stdint.h>
// the shell's "bt [list|scan|disconnect <id>]" (see bluetooth.c for the reply format); runs in the shell's task
void bluetooth_command(const char *args, void (*out)(void *ctx, const char *s), void *ctx);
// a PS4 controller's status byte -> battery percent and whether it is charging
void bluetooth_ds4_battery(uint8_t raw, int *percent, int *power);   // power: 0 on battery, 1 charging, 2 full on the cable
// an FTP session opened (true) or closed (false): while any is open WiFi gets its full share of the radio even with a
// Bluetooth controller connected (a 880K upload took 38 s or timed out with a pad, 7 s without); any task
void bluetooth_wifi_first(bool on);
// the USB controllers for "bt list" (mcu_hw.c): writes "pad u<n> usb ..." lines, returns how many
int mcu_hw_usb_pad_list(void (*out)(void *ctx, const char *s), void *ctx);

/* A PS4 pad on the cable and on Bluetooth at once counts once: the cable wins (docs/pad-cable-and-bluetooth-spec-
   2026-12-19.md). Matched by the pad's Bluetooth address (bd_addr_t order), which it gives over USB. */
// the cable in (USB task): marks the connected Bluetooth pad with this address as on the cable of USB pad usb_idx;
// returns its joystick index (*bt_idx its b<n>), NO_JOYSTICK if that pad is not on Bluetooth
uint8_t bluetooth_pad_cable_in(const uint8_t addr[6], int usb_idx, int *bt_idx);
// the cable out (USB task): unmarks the Bluetooth pad on USB pad usb_idx's cable, returns its joystick index or NO_JOYSTICK
uint8_t bluetooth_pad_cable_out(int usb_idx, int *bt_idx);
// a Bluetooth pad connecting (mcu_hw.c): the USB pad with this Bluetooth address, NO_JOYSTICK if none
uint8_t mcu_hw_usb_pad_by_bt_addr(const uint8_t addr[6], int *usb_idx);

#endif // _BLUETOOTH_H
