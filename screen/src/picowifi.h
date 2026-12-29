// Reading the Pico's WiFi state for the WiFi pages: `wifi status`, `wifi list` and (when asked) `wifi scan`,
// run in a background task so the screen never waits for the Pico. Changing anything (connect, join, forget)
// goes through the progress overlay instead (play.h opStart).
#pragma once
#include <Arduino.h>
#include <vector>

#include "pico.h"
#include "wifiparse.h"

enum FetchState { FETCH_IDLE, FETCH_BUSY, FETCH_DONE, FETCH_FAILED };

struct PicoWifi {
    bool haveStatus = false, haveSaved = false, haveScan = false;
    wifiparse::Status status;
    std::vector<wifiparse::Saved> saved;
    std::vector<wifiparse::Found> found;        // strongest first, as the Pico sorts them
    String error;                               // why the last fetch failed
};

// Start a fetch. False if one is already running or the Pico is busy with a launch or another operation.
// `scan` also asks for the networks in range (about 3 s on the Pico).
bool picoWifiFetch(Pico &pico, bool scan);
FetchState picoWifiState();
bool picoWifiScanning();                        // a scan is part of the fetch that is running
PicoWifi picoWifiSnapshot();                    // a copy of what is known so far
