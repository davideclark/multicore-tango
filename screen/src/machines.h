// Which machine the board runs, and whether a command may go out to it (the Android app's Board.kt). Every command of
// this screen passes machinesRefuse (Pico::command): one for the Amiga's drives never reaches an Acorn, and nothing
// restarts an Acorn by touching the card behind its back.
#pragma once
#include <Arduino.h>

#include "pico.h"
#include "picowifi.h"       // FetchState
#include "rules.h"

void machinesBegin(Pico &pico);
rules::Now machinesNow();                       // as last heard; running "" and error "" = not asked yet
rules::Update machinesUpdate();                 // `update`: what is installed, what is on the stick
bool machinesChanged();                         // true once after something above changed: redraw
bool machinesFetch(bool update);                // ask in the background; false: busy
FetchState machinesState();

// From the calling task:
bool machinesAsk(rules::Now &now, String &err);     // `machine`, now
bool machinesMayRead();                             // may the card be read (asks when the last answer is old)
String machinesRefuse(const String &command);       // "" or why this command can't go out

// What the calling task's commands are for. Without one: the Amiga, and nothing may restart an Acorn.
struct MachineJob {
    explicit MachineJob(const char *id, bool mayRestart = false);
    ~MachineJob();
};
