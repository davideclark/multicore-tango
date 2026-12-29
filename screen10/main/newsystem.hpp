// Moving this screen to another system (System page, "Other system"). Two files in /launcher carry it over the restarts:
//   setup.txt  the set-up pages come up although wifi.json is there; the screen talks to no Pico but the one picked
//   moved.txt  wifi.json is another system's now: at the next start the lists' copies are compared as a whole
#pragma once

bool newSystemAsked();          // setup.txt is there
bool newSystemAsk();            // writes it; then restart
void newSystemCancel();         // removes it: back to the system it belongs to
bool newSystemMoved();          // before the new wifi.json is written: moved.txt
void newSystemPrepare();
void acornPicturesAgain();  // once: titles whose picture is missing are asked for again (the open-file fault, 2026-12-29)        // at start, before the lists are read: what belonged to the old system is put away
