// The master title list on the Tang's card (docs/master-title-list-design-2026-12-07.md), kept on this screen.
// Port of esp32/src/libsync.cpp (the small screens): the Pico's list is copied into /launcher/lib/ by "lib read"
// (Bluetooth or WiFi); when its version moves on, the changed letter files come over, each title whose rev changed
// gets its detail file again (as tools/build_esp32_card.py made it), its pictures if they changed (the 10"'s sizes:
// cover-l, shot-l, icon-l), and its section's index is made again when a title came, went or its line changed.
// Machine choices follow the list ("machine"); one made here goes back to it (lib write + lib put).
#pragma once
#include <stdint.h>
#include <vector>

#include <string>

void libsyncBegin(bool run = true);  // run false (the set-up pages are up): nothing is read or sent
void libsyncRequest();                   // check the list's version (start, a section opened, every minute)
// titles whose page file the last reads wrote (section index 0-3: workbench games demos utils, << 16 | entry), once
std::vector<uint32_t> libsyncTakeTitles();
bool libsyncTakeSystem();               // system.json changed (the machines): true once
bool libsyncTakeMachines();              // the machine choices changed (overrides.json): true once
std::string libsyncTakeMessage();        // a message for a toast, once ("" if none)
std::string libsyncProgress();           // "Titles: 3 of 34" while copying, "" when idle
bool libsyncActive();                    // the Pico has a list: machine choices go to it
// a machine chosen on this screen ("" = the title's own), into the list in the background once the taps settle
void libsyncSetMachine(const char *section, uint16_t entry, const char *folder, const std::string &profile);
// the Amiga finished this title's slave update (its floppy's done marker): recorded in the list for every device
void libsyncWhdDone(const char *section, uint16_t entry, const char *folder);
// a title's own floppy drive count (1-4, 0 none) and disk plan (JSON array, "" none), into the list in the background
void libsyncSetDrives(const char *section, uint16_t entry, const char *folder, int drives, const std::string &planJson);
