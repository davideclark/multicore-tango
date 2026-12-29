// Favourite titles ("games/1583": the section's folder and the card entry number, as the pad mappings name them),
// shared by every client: the Pico's list (`fav`, Pico ble2b50+, src/favs.c). A Pico without it (older firmware):
// this screen's own /launcher/favorites.txt instead. One background task does every exchange in order, so a quick
// on-off-on ends as on, and the screen never waits for the Pico: a change shows at once and is put back only if
// the Pico refuses it.
#pragma once
#include <Arduino.h>

#include "pico.h"

void favsFetch(Pico &pico);                         // read the list (again) in the background
bool favsLoaded();                                  // a list has been read (from the Pico or this screen's card)
bool favsChanged();                                 // true once after the list changed: redraw
bool isFav(const String &title);
void favSet(Pico &pico, const String &title, bool on);
String favsTakeMessage();                           // a message for a toast, once ("" if none)
