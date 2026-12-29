// The launcher pages at 1280x800: the same structure as the S3 screens (esp32/src/ui.cpp): landing page, icon lists,
// A-Z jump, detail page, disks, screenshot, the launch overlay. Each page is drawn as a whole by one full-screen LVGL
// object (immediate mode, like the S3 canvas), and touches are handled the same way.
#pragma once
#include <string>

#include "catalog.hpp"

// Call with the LVGL lock held (lvgl_port_lock), after the sections are loaded.
void uiStart(Section *sections, int count);
// Footer text on the landing page (the screen's WiFi, the link to the Pico). Thread-safe.
void uiStatus(const std::string &s);
// A section's files changed on the card (upload.cpp): read its index again and reopen its icon packs, on the UI's own
// timer. Thread-safe. False if no section has that folder name.
bool uiReloadSection(const char *dir);
// The first-run setup pages are showing (no wifi.json on the card).
bool uiFirstRun();
