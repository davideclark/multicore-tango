// The launcher screens: landing page, icon lists, A-Z jump, detail page.
// Everything is composed in a PSRAM canvas and flushed, so scrolling is flicker-free.
#pragma once
#include <Arduino_GFX_Library.h>

#include "catalog.h"

void uiBegin(Arduino_Canvas *canvas, Section *sections, int sectionCount);   // canvas: BOARD_W x BOARD_H, from board.h
void uiTick();                          // call every loop; handles touch and redraws
void uiInvalidate();                    // redraw everything on the next tick
void uiStatus(const String &s);         // footer text on the landing page (WiFi state, ...)
bool uiFirstRun();                      // the first-run setup pages are showing (no wifi.json on the card yet)
// A section's files changed on the card (upload.cpp): read its index again and reopen its icon pack. Call from loop()
// (the UI's own thread). False if no section has that folder name.
bool uiReloadSection(const char *dir);
