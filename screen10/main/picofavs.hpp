// Favourite titles ("games/1583": the section's folder and the card entry number, as the pad mappings name them),
// shared by every client: the Pico's list (`fav`, Pico ble2b50+, src/favs.c). A Pico without it (older firmware):
// this screen's own /launcher/favorites.txt instead. A port of esp32/src/picofavs.cpp: one background task does
// every exchange in order; a change shows at once and is put back only if the Pico refuses it.
#pragma once
#include <string>

void favsFetch();                                   // read the list (again) in the background
bool favsLoaded();                                  // a list has been read (from the Pico or this screen's card)
bool favsChanged();                                 // true once after the list changed: redraw
bool isFav(const std::string &title);
void favSet(const std::string &title, bool on);
std::string favsTakeMessage();                      // a message for a toast, once ("" if none)
