// acorn.h: acorn-tango's additions (see acorn.c)
#ifndef ACORN_H
#define ACORN_H

#include <stdbool.h>
#include <stdint.h>
#include "../config.h"

// the core in the FPGA is one of acorn-tango's (its config is named "Acorn")
int acorn_core(void);
// an acorn-tango core answers (can be asked before its config has been read)
int acorn_present(void);

// it is our C64 (C64Nano with the hand-over)
bool acorn_c64(void);
bool acorn_a500(void);         // the Amiga core with the exact 68000
// once, after acorn_hop(): keep that answer; and the kept answer (for sdc.c, which needs it for every sector)
void acorn_remember_core(void);
int acorn_present_cached(void);
// go through the multiboot chain to the saved machine, first thing after the start
void acorn_hop(void);
// tell the core which machine is wanted, before it leaves its reset
void acorn_boot(void);
// keep this machine for the next starts (the menu's Machine entries)
void acorn_choose(int machine);
// keep the menu's settings, 0 = saved
int acorn_save_settings(void);
// the telnet/Bluetooth command "machine [beeb|master|electron|atom|amiga]": the answer goes to out
void acorn_machine_cmd(const char *arg, char *out, int size);

// kept over a power-off: 0, 1 stay in the rescue core once, 2 an update is wanted, 3 one is being written
int acorn_rescue_flag(void);
void acorn_store_tidy(void);     // at the start, before USB
bool acorn_store_erased(void);   // the last save put USB devices to sleep
bool acorn_rescue_set(int on);
// the update that was finished last (1-63); 0: none
bool acorn_update_done(int release);
int acorn_update_installed(void);
// "rescue start|end" (the rescue core); true: acorn_machine_switch() is to follow
bool acorn_rescue_cmd(const char *arg, char *out, int size);
// then, if another machine was chosen: start the hand-over
void acorn_machine_switch(void);
// once, after the core's menu has been read: the Machine page with all machines, on the Amiga too
void acorn_menu_add(void);
// a USB stick was put in (and is mounted) or taken out: names the update in the menu; the text to show, or NULL without an update
const char *acorn_update_stick(bool in);
// this button of the menu is the machine that runs
bool acorn_menu_running(const config_button_t *button);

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
// the menu's disk list (<fileselector ext="mmbdisk">): NULL or why there is none for this machine; the list of letters
// (letter NULL) or the disks under one (len = the disk's number), in sdc_readdir's form; the letter shown last
const char *acorn_disk_why_not(void);
struct sdc_dir;
struct sdc_dir *acorn_disk_dir(const char *letter);
const char *acorn_disk_letter(void);
// a disk was chosen: reset, *DIN 0 <number>, Shift+Break (in a task of its own)
void acorn_disk_start(int number);
// the start, step by step, for "machine" (each with its time since the Pico's start)
void acorn_trace(const char *fmt, ...);
// the card while the machine runs (acorn_disks.c): sdc.c asks before each sector; true = the machine was
// just stopped for it, wait for the FPGA
bool acorn_card_need(unsigned long sector, bool write);
// for sdc_lock_read() and sdc_unlock(); FTP: this file is about to be deleted, renamed or replaced
bool acorn_card_reader(bool on);
void acorn_card_replacing(const char *path);
// main.c, after the "ready" action: the card is the core's from now on
void acorn_card_started(void);
// after the FPGA first answers: wait until its replies are steady (its clock may still be settling)
void acorn_status_settle(void);
// the machine that runs: 0-3, -1 not known
int acorn_machine(void);
// where a character is on the running machine's keyboard (letters as with Caps Lock on); false: not there
bool acorn_keys_place(char c, uint8_t *usage, bool *shift);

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
