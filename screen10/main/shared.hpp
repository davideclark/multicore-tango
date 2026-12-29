// What this screen shares with the small ones (screen/src, compiled into both): which machine runs and what may go out to
// it, the Acorn list and the C64's games, and every start. shared.cpp gives those parts this screen's own link and card.
#pragma once
#include <string>
#include <vector>

#include "../../screen/src/acornlist.h"
#include "../../screen/src/machines.h"
#include "../../screen/src/multisync.h"
#include "../../screen/src/pico.h"

extern Pico pico;               // its commands go through picoCmd()
void sharedBegin();             // before the pages
std::vector<String> toStrings(const std::vector<std::string> &v);

// Holds the title lists' one reader (listfiles.h) for the Amiga's list: a Play saves Acorn changes from its own task.
struct AmigaListGuard {
  AmigaListGuard();
  ~AmigaListGuard();
  AmigaListGuard(const AmigaListGuard &) = delete;
  void *scope;
};
