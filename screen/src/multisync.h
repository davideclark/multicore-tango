// The Acorns' list, its pictures and the C64's games, copied to this screen by the libsync task.
#pragma once
#include <Arduino.h>
#include <vector>

void multisyncBegin();                          // before the UI: reads what waits to be saved
void multisyncCheck();                          // libsync task: the Acorns' list version, and what changed
void multisyncWork();                           // libsync task, twice a second: a slice of the rest
void multisyncC64();                            // look at the C64's games (its page was opened)
void multisyncPicture(int section, uint16_t entry);     // this Acorn title's picture now (its page is open)
String multisyncProgress();                     // for the footer, "" when idle
String multisyncTakeMessage();                  // a toast, once
uint8_t multisyncTakeChanged();                 // bits 0-3: ACORN_DIRS, 4: the C64: read their index again
std::vector<uint32_t> multisyncTakeTitles();    // Acorn titles (section 0-3 << 16 | entry) with a new record or picture
bool multisyncC64Looked();                      // the C64's folder has been read since the start

// A C64 game as c64.txt has it.
struct C64Entry { uint16_t id = 0; String picture; std::vector<String> files; };
bool c64Entry(uint16_t id, C64Entry &out);
