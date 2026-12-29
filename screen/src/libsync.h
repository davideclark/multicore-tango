// The master title list on the Tang's card (docs/master-title-list-design-2026-12-07.md), kept on this screen.
//
// The Pico's list (src/FPGA-Companion/src/lib.c) is copied into /launcher/lib/ on this screen's card by "lib read"
// (over Bluetooth or WiFi, whichever link the screen uses: there is no FTP over Bluetooth). When its version moves on,
// the letter files that changed come over, and each title whose rev changed gets its detail file again (as
// tools/build_esp32_card.py made it), its pictures if they changed, and its section's index is made again; the UI
// then reloads that section. Machine choices are in the list ("machine"): this screen's overrides.json follows it,
// and a choice made here goes back to the list (lib write + lib put). One background task does all of it.
#pragma once
#include <Arduino.h>

#include "pico.h"

void libsyncBegin(Pico &pico);
void libsyncRequest();                  // check the list's version (start, a section opened, Refresh)
// titles whose page file the last reads wrote (section index 0-3 as in libsyncTakeChanged << 16 | entry), once
std::vector<uint32_t> libsyncTakeTitles();
uint8_t libsyncTakeChanged();           // sections (bit i: workbench, games, demos, utils) to reload, once;
                                         // 0x40 the machines (system.json), 0x80 machine choices only
String libsyncTakeMessage();            // a message for a toast, once ("" if none)
String libsyncProgress();               // "Titles: 3 of 34" while copying, "" when idle
bool libsyncActive();                   // the Pico has a list: machine choices go to it
// a machine chosen on this screen ("" = the title's own), into the list in the background
void libsyncSetMachine(const char *section, uint16_t entry, const char *folder, const String &profile);
// a title's own floppy drive count (1-4, 0 none) and disk plan (JSON array, "" none), into the list in the background
void libsyncSetDrives(const char *section, uint16_t entry, const char *folder, int drives, const String &planJson);
// the Amiga finished this title's slave update (its floppy's done marker): recorded in the list for every device
void libsyncWhdDone(const char *section, uint16_t entry, const char *folder);
