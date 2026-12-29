// The launcher's data on the ESP32's microSD card, built by
// tools/build_esp32_card.py. A section's index is read once into PSRAM and
// the entries point into that buffer; everything else is read on demand.
#pragma once
#include <Arduino.h>
#include <vector>

struct Entry {
    uint16_t id;
    const char *title;
    const char *flags;      // A = AGA, U = unsupported, W = warning; Acorn: T = tested
    uint16_t disks;         // how many; an Acorn title: the number of the disk it is on (0 none)
    const char *folder;
    const char *sub;        // developer, or machine for a Workbench; may be empty
};

struct Section {
    Section(const char *n, const char *d) : name(n), dir(d) {}
    const char *name;       // shown on the landing page
    const char *dir;        // folder and index name on the card
    std::vector<Entry> entries;
    char *buf = nullptr;
};

bool loadSection(Section &s);

// /launcher/<dir>/NN/NNNN<ext>
String entryPath(const Section &s, uint16_t id, const char *ext);

// Whole file into PSRAM (caller frees with free()); nullptr if missing.
char *slurp(const char *path, size_t &len);
