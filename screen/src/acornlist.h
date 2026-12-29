// The Acorns' title list (docs/card-format-acorn.md) as this screen has it: the letter files of the Pico's card, copied to
// /launcher/acorn/ by multisync.cpp, with this screen's own changes on top until the card has them. A change waits when
// saving would restart the machine (the Atom): it goes with the next Play (the Android app's AcornChanges.kt).
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

#include "rules.h"

constexpr const char *ACORN_DIRS[4] = {"beeb", "electron", "atom", "disks"};
constexpr const char *ACORN_LOC = "/launcher/acorn";

bool acornSystem(rules::System &out);           // the machines (system.json); false: not on this screen yet
char acornLetter(const char *sec, uint16_t entry, const char *folder);      // its letter file
bool acornRecord(const char *sec, uint16_t entry, char letter, JsonDocument &out);  // with the changes on top

bool acornIsFav(const String &id);              // "beeb/356"
void acornSetFav(const String &id, bool on);
// a field of a record, as JSON text ("" = none); saved in the background as soon as the card may be written
void acornChange(const char *sec, uint16_t entry, char letter, const char *field, const std::string &value);
int acornPending();                             // changes not on the card yet
String acornWhy();                              // why they wait: "atom" / "acorn" = saving restarts it, "" = being saved
bool acornFlush(String &why);                   // send them now, from the calling task (a MachineJob decides on restarts)
