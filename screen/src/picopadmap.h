// A title's pad mapping (docs/pad-key-mapping-design-2026-11-28.md), for the Controls page: as the 10" screen's
// (esp32p4/main/picofetch.cpp). The Pico keeps it on its card; `padmap show <title>` reads it without making it live.
// An edit (`padmap set|clear <title> ...`) runs first in the same task, so the page always shows what the Pico has
// after the change.
#pragma once
#include <Arduino.h>
#include <utility>
#include <vector>

#include "pico.h"
#include "picowifi.h"       // FetchState

struct PicoPadmap {
    bool have = false;       // a good reply for `title`
    bool supported = true;   // false: an older Pico without `padmap show` (needs ble2b36)
    bool live = false;       // this title is the running game: changes work straight away
    bool stick = false;      // the Pico maps the left stick apart from the D-pad (lup..lright; ble2b38 and later)
    String title;            // "games/1583"
    std::vector<std::pair<String, String>> map[2];   // [0] port 1, [1] port 2: input -> target (hex key or up/down/...)
    String error;            // why the last fetch or edit failed
};

// Read `title`'s mapping, after running `edit` (if any). False if a fetch runs already or a launch is going on.
bool picoPadmapFetch(Pico &pico, const String &title, const String &edit = "");
FetchState picoPadmapState();
PicoPadmap picoPadmapSnapshot();
