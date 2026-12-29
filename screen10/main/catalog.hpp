// The launcher's data on the microSD card. The types and calls are the small screens' (screen/src/catalog.h); paths may be
// given with or without SD_ROOT, and entryPath() gives them with it.
#pragma once
#include <string>

#include "../../screen/src/catalog.h"

bool fileExists(const std::string &path);
