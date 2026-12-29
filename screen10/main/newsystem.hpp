// This screen and several systems (System page, "Other system"), as the phone app keeps them: each has its own lists,
// pictures, favourites and choices. The one in use has them in /launcher, where everything reads them; the others wait in
// /systems/<their Pico's Bluetooth address, without colons>. wifi.json (the networks, and which system) stays.
// Files in /launcher that carry a change over the restarts:
//   setup.txt     the set-up pages come up although wifi.json is there; the screen talks to no Pico but the one picked
//   moved.txt     "<old> <new>": wifi.json is the new system's; at the next start the folders are changed over
//   moved-in.txt  the old system's files are all out, the new one's are being moved in
#pragma once
#include <string>

bool newSystemAsked();          // setup.txt is there
bool newSystemAsk();            // writes it; then restart
void newSystemCancel();         // removes it: back to the system it belongs to
bool newSystemMoved(const std::string &oldBle, const std::string &newBle);  // before the new wifi.json is written
bool newSystemKept(const std::string &ble);                                 // its lists wait on this card
// At start, before the lists are read: changes the folders over. Cut off, it goes on at the next start. A system this
// screen hasn't had starts with a copy of the other's titles and pictures, compared as a whole by the next sync.
// False: the card doesn't let it, and the lists must not be used (they may be the other system's).
bool newSystemPrepare(void (*say)(const char *));
void acornPicturesAgain();      // once: titles whose picture is missing are asked for again (the open-file fault, 2026-12-29)
