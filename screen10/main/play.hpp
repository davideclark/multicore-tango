// Every start and change of drives: the small screens' play.cpp (screen/src), here without the link as an argument.
#pragma once
#include "../../screen/src/play.h"
#include "shared.hpp"

inline bool swapStart(int d, const std::string &path, const std::string &label, bool protect = false) { return swapStart(pico, d, path, label, protect); }
inline bool savedDiskStart(int d, const std::string &name, bool create) { return savedDiskStart(pico, d, name, create); }
inline bool ejectStart(int d) { return ejectStart(pico, d); }
inline bool blankStart(int d) { return blankStart(pico, d); }
inline bool writeProtectStart(bool protect, const std::vector<std::string> &in) { return writeProtectStart(pico, protect, toStrings(in)); }
inline bool playStart(const PlayRequest &r) { return playStart(pico, r); }
inline bool opStart(const std::vector<std::string> &cmds, const std::string &subject, const std::string &done, const char *run,
                    const char *ok, const char *fail, uint32_t timeoutMs = 8000, const char *machine = "amiga") {
  return opStart(pico, toStrings(cmds), subject, done, run, ok, fail, timeoutMs, machine);
}
