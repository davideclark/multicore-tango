// acorn.h: acorn-tango's additions (see acorn.c)
#ifndef ACORN_H
#define ACORN_H

#include <stdbool.h>
#include <stdint.h>

// the core in the FPGA is one of acorn-tango's (its config is named "Acorn")
int acorn_core(void);
// an acorn-tango core answers (can be asked before its config has been read)
int acorn_present(void);
// go through the multiboot chain to the saved machine, first thing after the start
void acorn_hop(void);
// tell the core which machine is wanted, before it leaves its reset
void acorn_boot(void);
// keep this machine for the next starts (the menu's Machine entries)
void acorn_choose(int machine);
// keep the menu's settings, 0 = saved
int acorn_save_settings(void);
// the telnet/Bluetooth command "machine [beeb|master|electron|atom]": the answer goes to out
void acorn_machine_cmd(const char *arg, char *out, int size);

// then, if another machine was chosen: start the hand-over
void acorn_machine_switch(void);

// ---- the SD card (acorn_disks.c) ----
// hold the machine in reset (again: the core lets go 3 s after a hold): the card is the Pico's meanwhile
void acorn_card_hold(void);
// at the start, with the card held: read BEEB.MMB's catalogue
void acorn_card_read(void);
// the formatted disks in BEEB.MMB: how many, and number/name of the n-th (in the file's order)
int acorn_disk_count(void);
const char *acorn_disk(int n, int *number);
// for "machine": what was read from the card
void acorn_card_report(char *out, int size);

// ---- the keyboard (acorn_keys.c) ----
#define ACORN_ELECTRON 2
#define ACORN_ATOM     3
#define ACORN_KEYS_PC   0   // struct hid_kbd_state_S.layout
#define ACORN_KEYS_A500 1
void acorn_keys_init(int machine);
uint8_t acorn_keys_layout(uint16_t vid, uint16_t pid);
// a key (USB usage) or modifier (bit number) goes down or up
void acorn_key(uint8_t layout, uint8_t code, bool mod, bool down);
void acorn_keys_release_all(void);
// Ctrl + right Alt + K: returns the text for the screen
const char *acorn_keys_toggle(void);
void acorn_keys_cmd(const char *arg, char *out, int size);
// its settings, kept with the others (acorn.c)
uint8_t acorn_keys_get(void);
bool acorn_keys_set(uint8_t v);
// the menu's "Keyboard:" (K) and "PC keys:" (U) were changed: returns the new settings
uint8_t acorn_keys_from_menu(int k, int u);

#endif
