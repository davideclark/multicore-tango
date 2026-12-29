// See newsystem.hpp. The title numbers are the same on every board, so the copies stay as a start: with every title's rev
// set to 0 the next sync looks at each one again, and pictures are only fetched where they differ.
#include "newsystem.hpp"

#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "esp_log.h"
#include "sdcard.h"

namespace {
const char *ASK = SD_ROOT "/launcher/setup.txt", *MOVED = SD_ROOT "/launcher/moved.txt";
const char *TAG = "newsystem";

bool there(const std::string &p) {
  FILE *f = fopen(p.c_str(), "rb");
  if (f) fclose(f);
  return f != nullptr;
}

bool put(const char *p) {
  FILE *f = fopen(p, "wb");
  if (!f) return false;
  bool ok = fputs("1\n", f) >= 0;
  return fclose(f) == 0 && ok;
}

// a letter file with every rev 0 ("<entry> TAB <rev> TAB <record>"), by way of a temporary file
void zeroRevs(const std::string &path) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return;
  std::string t, o;
  std::vector<char> buf(4096);
  size_t n;
  while ((n = fread(buf.data(), 1, buf.size(), f)) > 0) t.append(buf.data(), n);
  fclose(f);
  o.reserve(t.size());
  for (size_t p = 0; p < t.size();) {
    size_t e = t.find('\n', p);
    e = e == std::string::npos ? t.size() : e + 1;
    size_t a = t.find('\t', p), b = a == std::string::npos ? a : t.find('\t', a + 1);
    if (b != std::string::npos && b < e) {
      o.append(t, p, a + 1 - p);
      o += '0';
      o.append(t, b, e - b);
    }
    p = e;
  }
  std::string tmp = path + ".new";
  if (!(f = fopen(tmp.c_str(), "wb"))) return;
  bool ok = fwrite(o.data(), 1, o.size(), f) == o.size();
  ok = fclose(f) == 0 && ok;
  remove(ok ? path.c_str() : tmp.c_str());
  if (ok) rename(tmp.c_str(), path.c_str());
}
}  // namespace

bool newSystemAsked() { return there(ASK); }
bool newSystemAsk() { return put(ASK); }
void newSystemCancel() { remove(ASK); }
bool newSystemMoved() { return put(MOVED); }

void newSystemPrepare() {
  if (!there(MOVED)) return;
  ESP_LOGI(TAG, "another system now: its lists are compared as a whole");
  const std::string L = SD_ROOT "/launcher/";
  // choices and stars that were the old system's: never sent to the new one, but kept beside
  for (const char *n : {"overrides.json", "favorites.txt", "acorn-changes.json"}) {
    if (!there(L + n)) continue;
    remove((L + n + ".old").c_str());
    rename((L + n).c_str(), (L + n + ".old").c_str());
  }
  for (const char *dir : {"lib", "acorn"}) {
    std::string d = L + dir + "/";
    // the version goes first: without it the next sync reads every letter file
    for (const char *n : {"version.txt", "log.off", "pending.mask", "system.json", "pictures.txt"}) remove((d + n).c_str());
    for (const char *sec : {"workbench", "games", "demos", "utils", "beeb", "electron", "atom", "disks"})
      for (const char *c = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_"; *c; c++) zeroRevs(d + sec + "/" + *c + ".txt");
  }
  remove(MOVED);  // last: cut off before, it is done again
}

void acornPicturesAgain() {
  const char *mark = SD_ROOT "/launcher/pictures-again.txt";
  if (there(mark)) return;
  remove(SD_ROOT "/launcher/acorn/pictures.txt");
  put(mark);
}
