// Reading the Pico's WiFi state (WiFi pages) and its controllers (Controllers page) in background tasks, so the
// screen never waits for the Pico. Ports of esp32/src/picowifi.cpp and picopads.cpp; the reply parsers are the S3
// screens' own (esp32/src/wifiparse.h, padparse.h, tested on the PC by tools/esp32_parse_test). Changing anything
// (connect, join, forget, scan for a pad, disconnect) goes through the progress overlay instead (play.hpp opStart).
#pragma once
#include <string>
#include <vector>

#include "../../screen/src/diskparse.h"
#include "../../screen/src/fetchstate.h"
#include "../../screen/src/padparse.h"
#include "../../screen/src/wifiparse.h"


struct PicoWifi {
  bool haveStatus = false, haveSaved = false, haveScan = false;
  wifiparse::Status status;
  std::vector<wifiparse::Saved> saved;
  std::vector<wifiparse::Found> found;  // strongest first, as the Pico sorts them
  std::string error;                    // why the last fetch failed
};

// `wifi status`, `wifi list` and (scan) `wifi scan`. False if a fetch is running or the Pico is busy with an operation.
bool picoWifiFetch(bool scan);
FetchState picoWifiState();
bool picoWifiScanning();
PicoWifi picoWifiSnapshot();
// The Pico's own network as it last reported it ("no WiFi" if none), "" if not known yet: for the footer.
std::string picoNetwork();

struct PicoPads {
  bool have = false;  // at least one good reply
  padparse::List list;
  std::string error;
};

bool picoPadsFetch();  // `bt list`
FetchState picoPadsState();
PicoPads picoPadsSnapshot();

// My disks: the Pico's saved disks and what each drive holds (the Pico is the only list; nothing is kept here).
struct PicoDisks {
  bool have = false;  // at least one good reply
  diskparse::Listing list;
  diskparse::Drives drives;
  int writeProtect = -1;  // the core's option P: 1 protected, 0 writing enabled, -1 not known
  int driveCount = -1;    // option D + 1: the floppy drives the Amiga has now, -1 not known
  std::string error;
};

bool picoDisksFetch();  // `ls Saved` and `drives`
FetchState picoDisksState();
PicoDisks picoDisksSnapshot();

// A title's pad mapping (docs/pad-key-mapping-design-2026-11-28.md), for the Controls page. The Pico keeps it on its
// card; `padmap show <title>` reads it without making it live. An edit (`padmap set|clear <title> ...`) runs first
// in the same task, so the page always shows what the Pico has after the change.
struct PicoPadmap {
  bool have = false;       // a good reply for `title`
  bool supported = true;   // false: an older Pico without `padmap show` (needs ble2b36)
  bool live = false;       // this title is the running game: changes work straight away
  bool stick = false;      // the Pico maps the left stick apart from the D-pad (lup..lright; ble2b38 and later)
  std::string title;       // "games/1583"
  std::vector<std::pair<std::string, std::string>> map[2];  // [0] port 1, [1] port 2: input -> target (hex key or up/down/...)
  std::string error;       // why the last fetch or edit failed
};

bool picoPadmapFetch(const std::string &title, const std::string &edit = "");  // false if busy

// A slave update floppy's done marker (docs/whdupdate-done-2026-12-03.md): `whddone <floppy>` (Pico ble2b39+).
// state: 1 done (the Amiga finished the update), 0 not done, -1 unknown (an older floppy or Pico, or no answer).
struct PicoWhdDone {
  std::string adf;
  int state = -1;
};
bool picoWhdDoneFetch(const std::string &adf);  // false if busy
FetchState picoWhdDoneState();
PicoWhdDone picoWhdDoneSnapshot();
FetchState picoPadmapState();
PicoPadmap picoPadmapSnapshot();
