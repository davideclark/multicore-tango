// My disks: the Pico's saved disks (`ls Saved`), what each drive holds (`drives`) and the floppy write protection
// (option P from a bare `set`), read in a background task like picopads.cpp. The Pico's folder is the only list:
// nothing is kept on this screen. Making and inserting disks goes through the progress overlay (play.h).
#pragma once
#include <Arduino.h>

#include "diskparse.h"
#include "pico.h"
#include "picowifi.h"       // FetchState

struct PicoDisks {
    bool have = false;      // at least one good reply
    diskparse::Listing list;
    diskparse::Drives drives;
    int writeProtect = -1;  // option P: 1 protected, 0 writing enabled, -1 not known
    int driveCount = -1;    // option D + 1: the floppy drives the Amiga has now, -1 not known
    String error;           // why the last fetch failed
};

// Start a fetch. False if one is already running or the Pico is busy with a launch or another operation.
bool picoDisksFetch(Pico &pico);
FetchState picoDisksState();
PicoDisks picoDisksSnapshot();  // a copy of what is known so far

// A slave update floppy's done marker (docs/whdupdate-done-2026-12-03.md): `whddone <floppy>` (Pico ble2b39+).
// state: 1 done (the Amiga finished the update), 0 not done, -1 unknown (an older floppy or Pico, or no answer).
struct PicoWhdDone {
    String adf;
    int state = -1;
};
bool picoWhdDoneFetch(Pico &pico, const String &adf);  // false if busy
FetchState picoWhdDoneState();
PicoWhdDone picoWhdDoneSnapshot();
