// Reading the Pico's controllers for the Controllers page: `bt list` in a background task, like picowifi.cpp, so
// the screen never waits for the Pico. Scan and disconnect go through the progress overlay (play.h opStart).
#pragma once
#include <Arduino.h>

#include "padparse.h"
#include "pico.h"
#include "picowifi.h"       // FetchState

struct PicoPads {
    bool have = false;      // at least one good reply
    padparse::List list;
    String error;           // why the last fetch failed
};

// Start a fetch. False if one is already running or the Pico is busy with a launch or another operation.
bool picoPadsFetch(Pico &pico);
FetchState picoPadsState();
PicoPads picoPadsSnapshot();    // a copy of what is known so far
