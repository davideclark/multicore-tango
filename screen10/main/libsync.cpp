// Port of esp32/src/libsync.cpp for the 10" (see libsync.hpp). Differences from the small screens: std::string and
// stdio files under SD_ROOT; the 10"'s picture sizes (.cvh, .sch, the 72x96 icon in <section>.ich); a game's manual is
// only listed in its detail file when its pages are on this card (the 10" shows them); sections are reloaded through
// uiReloadSection(), which any task may call.
#include "libsync.hpp"

#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <mbedtls/base64.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>
#include <set>
#include <map>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "catalog.hpp"
#include "ftpget.hpp"
#include "net.h"
#include "picocmd.hpp"
#include "sdcard.h"
#include "shared.hpp"
#include "ui.hpp"

namespace {
const char *DIRS[4] = {"workbench", "games", "demos", "utils"};  // main.cpp's sections, in order
const std::string LAUNCH = SD_ROOT "/launcher";
const std::string LOC = SD_ROOT "/launcher/lib";
const size_t ICON_BYTES = 72 * 96 * 2;  // <section>.ich
const size_t PIECE = 3072;              // lib read's largest piece (Pico ble2b55+; an older one sends 768)
const size_t WPIECE = 150;              // lib write: base64 of it fits a 256-character command line
const int FORMAT = 2;                   // this screen's copy (as the small screens' format 2)

uint32_t millisNow() { return (uint32_t)(esp_timer_get_time() / 1000); }

struct Buf {
  char *p = nullptr;
  size_t n = 0, cap = 0;
  Buf() {}
  Buf(const Buf &) = delete;
  ~Buf() { free(p); }
  bool add(const void *d, size_t k) {
    if (n + k + 1 > cap) {
      size_t c = std::max(cap * 2, n + k + 1 + 4096);
      char *q = (char *)heap_caps_realloc(p, c, MALLOC_CAP_SPIRAM);
      if (!q) return false;
      p = q;
      cap = c;
    }
    memcpy(p + n, d, k);
    n += k;
    p[n] = 0;
    return true;
  }
  void clear() {
    n = 0;
    if (p) p[0] = 0;
  }
};

struct Op {
  uint8_t kind;  // 0 check the list, 1 a machine choice, 2 a slave update the Amiga finished, 3 drives and disk plan
  char section[12];
  uint16_t entry;
  char letter;
  char profile[16];
  int8_t drives;   // kind 3: 1-4, 0 none of its own
  char plan[160];  // kind 3: its plan as JSON ([0,"ppDroids",-1]), "" none of its own
};

QueueHandle_t q_;
SemaphoreHandle_t mu_;
volatile bool machines_, active_, system_;
bool refused_;  // a machine choice was refused: the button follows the list after the next read
std::string msg_, progress_;
std::vector<uint32_t> titles_;  // titles whose page file was written (section index << 16 | entry), under mu_

void setProgress(const std::string &s) {
  xSemaphoreTake(mu_, portMAX_DELAY);
  progress_ = s;
  xSemaphoreGive(mu_);
}
void setMessage(const std::string &s) {
  xSemaphoreTake(mu_, portMAX_DELAY);
  msg_ = s;
  xSemaphoreGive(mu_);
}

// ------------------------------------------------------------------ the Pico's files, by "lib read"
enum ReadResult { RD_OK, RD_NOFILE, RD_NOLIST, RD_FAIL };

// from `start` (the pieces' offsets are the file's); total: the file's size
ReadResult remoteRead(const std::string &rel, Buf &out, size_t start = 0, size_t *total = nullptr) {
  out.clear();
  if (net_up() && machinesMayRead()) {  // whole files by FTP over WiFi; on any failure (or a missing file: `lib read` tells a missing list
                   // apart) the way below, over Bluetooth or telnet
    bool sizeOnly = start == (size_t)-2;
    size_t size = 0;
    FtpResult r = ftpRead("", "/Launcher/library/" + rel, sizeOnly ? 0 : start, sizeOnly,
                          [&](const void *d, size_t k) { return out.add(d, k); }, &size);
    if (r == FTP_OK) {
      if (total) *total = size;
      return RD_OK;
    }
    out.clear();
  }
  size_t off = start, size = (size_t)-1;
  int tries = 0;
  static uint8_t data[PIECE + 8];
  static char b64[4200];
  while (off < size) {
    std::vector<std::string> lines;
    std::string err;
    if (!picoCmd("lib read " + rel + " " + std::to_string(off) + " " + std::to_string(PIECE), lines, err, 10000)) {
      if (++tries > 3) return RD_FAIL;
      continue;
    }
    bool any = false, sized = false;
    for (const std::string &l : lines) {
      size_t d = l.find("DATA ");
      if (d != std::string::npos) {  // a piece; a console message landing in it spoils its CRC: asked again
        unsigned long o, n, crc;
        if (sscanf(l.c_str() + d, "DATA %lu %lu %lx %4199s", &o, &n, &crc, b64) == 4 && o == off && n <= PIECE) {
          size_t got = 0;
          if (mbedtls_base64_decode(data, sizeof data, &got, (const unsigned char *)b64, strlen(b64)) == 0 &&
              got == n && esp_rom_crc32_le(0, data, n) == crc) {
            if (!out.add(data, n)) return RD_FAIL;
            off += n;
            any = true;
          }
        }
        continue;
      }
      if (l.find("ERROR: no such file") != std::string::npos) return RD_NOFILE;
      if (l.find("unknown command") != std::string::npos || l.find("usage: lib") != std::string::npos ||
          l.find("no title list") != std::string::npos)
        return RD_NOLIST;
      size_t k = l.find("OK ");
      if (k != std::string::npos && isdigit((unsigned char)l[k + 3])) {
        size = strtoul(l.c_str() + k + 3, nullptr, 10);
        sized = true;
        if (total) *total = size;
      }
    }
    if (!sized || (!any && off < size)) {
      if (++tries > 3) return RD_FAIL;
    } else
      tries = 0;
  }
  return RD_OK;
}

// ------------------------------------------------------------------ this screen's card
void makeDirs(const std::string &full) {
  for (size_t at = strlen(SD_ROOT) + 1; (at = full.find('/', at)) != std::string::npos; at++)
    mkdir(full.substr(0, at).c_str(), 0775);  // EEXIST is fine
}

bool writeFile(const std::string &path, const char *d, size_t n) {
  std::string tmp = path + ".tmp";
  makeDirs(path);
  remove(tmp.c_str());
  FILE *f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  size_t done = n ? fwrite(d, 1, n, f) : 0;
  fclose(f);
  if (done != n) {
    remove(tmp.c_str());
    return false;
  }
  remove(path.c_str());
  return rename(tmp.c_str(), path.c_str()) == 0;
}

// an icon into its slot in <section>.ich (72x96 RGB565 icons, entry id * 13824)
void writeIcon(const char *sec, uint16_t id, const char *d, size_t n) {
  std::string p = LAUNCH + "/" + sec + ".ich";
  FILE *f = fopen(p.c_str(), "r+b");
  if (!f && !fileExists(p)) f = fopen(p.c_str(), "w+b");  // only a new one: this mode empties a file
  if (!f) return;
  fseek(f, 0, SEEK_END);
  size_t at = (size_t)id * ICON_BYTES, sz = (size_t)ftell(f);
  static const uint8_t zero[512] = {0};
  while (sz < at) {  // a new number past the end: blank slots up to it
    size_t k = std::min((size_t)512, at - sz);
    fwrite(zero, 1, k, f);
    sz += k;
  }
  fseek(f, (long)at, SEEK_SET);
  fwrite(d, 1, n, f);
  fclose(f);
}

// ------------------------------------------------------------------ the screen's files from a record
// (as tools/build_esp32_card.py makes them)

// UTF-8 to the board font's ASCII, as build_esp32_card.py's ascii_text()
std::string ascii(const char *s) {
  std::string o;
  if (!s) return o;
  o.reserve(strlen(s));
  static const char *latin = "AAAAAA?CEEEEIIII?NOOOOO??UUUUY??aaaaaa?ceeeeiiii?nooooo??uuuuy?y";
  for (const unsigned char *p = (const unsigned char *)s; *p;) {
    uint32_t c;
    if (*p < 0x80) {
      c = *p++;
    } else if ((*p & 0xE0) == 0xC0 && p[1]) {
      c = ((*p & 0x1F) << 6) | (p[1] & 0x3F);
      p += 2;
    } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
      c = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
      p += 3;
    } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
      p += 4;
      continue;
    } else {
      p++;
      continue;
    }
    if (c == '\t') { o += ' '; continue; }
    if (c == '\r') continue;
    if (c < 0x80) { o += (char)c; continue; }
    switch (c) {
      case 0x2018: case 0x2019: o += '\''; continue;
      case 0x201C: case 0x201D: o += '"'; continue;
      case 0x2013: case 0x2014: o += '-'; continue;
      case 0x2026: o += "..."; continue;
      case 0xDF: o += "ss"; continue;
      case 0xE6: o += "ae"; continue;
      case 0xC6: o += "AE"; continue;
      case 0xF8: o += 'o'; continue;
      case 0xD8: o += 'O'; continue;
      case 0x153: o += "oe"; continue;
      case 0xA0: o += ' '; continue;
    }
    if (c >= 0xC0 && c <= 0xFF && latin[c - 0xC0] != '?') o += latin[c - 0xC0];
  }
  return o;
}

std::string squeeze(const std::string &s) {  // " ".join(s.split())
  std::string o;
  bool sp = false;
  for (char c : s) {
    if (c == ' ' || c == '\n' || c == '\t') {
      sp = !o.empty();
      continue;
    }
    if (sp) {
      o += ' ';
      sp = false;
    }
    o += c;
  }
  return o;
}

bool str(JsonVariantConst v) { return v.is<const char *>() && strlen(v.as<const char *>()) > 0; }
std::string sv(JsonVariantConst v) { return std::string(v | ""); }

std::string idxLine(const char *sec, uint16_t id, JsonObjectConst r) {
  bool wb = !strcmp(sec, "workbench");
  char idb[8];
  snprintf(idb, sizeof idb, "%04u", id);
  std::string flags, sub;
  if (!wb) {
    if (r["aga"] | false) flags += 'A';
    if (!r["unsupported"].isNull()) flags += 'U';
    if (!r["warn"].isNull()) flags += 'W';
  }
  if (wb)
    sub = sv(r["profile"]) + ", Kickstart " + sv(r["kickstart"]);
  else if (!strcmp(sec, "games"))
    sub = squeeze(ascii(str(r["developer"]) ? r["developer"].as<const char *>() : (r["publisher"] | "")));
  else {
    std::string a = sv(r["developer"]), b = sv(r["year"]);
    sub = squeeze(ascii((a + (!a.empty() && !b.empty() ? ", " : "") + b).c_str()));
  }
  return std::string(idb) + '\t' + ascii(r["title"] | "") + '\t' + flags + '\t' + std::to_string(r["disks"].size()) +
         '\t' + (wb ? std::string() : sv(r["folder"])) + '\t' + sub;
}

void detailJson(const char *sec, uint16_t id, JsonObjectConst r, JsonDocument &sys, std::string &out) {
  JsonDocument d;
  bool wb = !strcmp(sec, "workbench"), games = !strcmp(sec, "games");
  d["title"] = ascii(r["title"] | "");
  if (wb) {
    for (const char *k : {"profile", "kickstart", "about"})
      if (r[k].is<const char *>()) d[k] = ascii(r[k]);
    if (!r["options"].isNull()) d["options"] = r["options"];
  } else {
    d["key"] = r["key"];
    d["folder"] = r["folder"];
    d["lang"] = r["lang"] | "en";
    d["aga"] = r["aga"] | false;
  }
  JsonArray ds = d["disks"].to<JsonArray>();
  for (JsonVariantConst k : r["disks"].as<JsonArrayConst>()) {
    JsonObject o = ds.add<JsonObject>();
    o["l"] = k["label"];
    o["p"] = k["path"];
  }
  if (wb) {
    JsonArray h = d["hdd"].to<JsonArray>();
    if (r["hdd"].is<const char *>()) h.add(r["hdd"]);
    else
      for (JsonVariantConst x : r["hdd"].as<JsonArrayConst>()) h.add(x);
  } else {
    for (const char *k : {"profile", "options", "unsupported", "warn", "drives", "plan"})  // drives, plan: 2026-12-14
      if (!r[k].isNull()) d[k] = r[k];
    for (const char *k : {"description", "developer", "publisher", "year"})
      if ((games || strcmp(k, "publisher")) && str(r[k])) d[k] = ascii(r[k]);
    if (games && !r["links"].isNull()) d["links"] = r["links"];
    JsonObjectConst w = r["whd"];
    JsonObject sw = sys["whd"];
    if (!w.isNull() && !sw.isNull()) {  // Play WHDLoad: the hard-disk Workbench's machine and disks
      JsonObject o = d["whd"].to<JsonObject>();
      o["profile"] = sw["profile"];
      o["options"] = sw["options"];  // a demo's own on top: its disk (demos.hdf), its memory
      for (JsonPairConst kv : w["options"].as<JsonObjectConst>()) o["options"][kv.key()] = kv.value();
      JsonArray hh = o["hdd"].to<JsonArray>();
      if (w["hdd"].size())
        for (JsonVariantConst x : w["hdd"].as<JsonArrayConst>()) hh.add(x);
      else
        for (JsonVariant x : sw["hdd"].as<JsonArray>()) hh.add(x);
      o["adf"] = sw["adf"];
      JsonArray l = o["l"].to<JsonArray>();
      for (JsonVariantConst x : w["launch"].as<JsonArrayConst>()) {
        JsonObject e = l.add<JsonObject>();
        e["n"] = ascii(x["label"] | "");
        e["c"] = x["command"];
      }
      JsonObjectConst u = w["update"];
      if (!u.isNull()) {  // a newer slave: its update floppy on the Tang's card
        std::string t;
        for (JsonVariantConst s : u["slaves"].as<JsonArrayConst>()) {
          if (!t.empty()) t += "; ";
          t += sv(s["slave"]) + ": " + sv(s["from"]) + " -> " + sv(s["to"]);
        }
        JsonObject uo = o["u"].to<JsonObject>();
        uo["adf"] = u["adf"];
        uo["t"] = ascii(t.c_str());
      }
    }
  }
  // a game's manual, as the PC's card: only when its pages are on this card (the 10" shows them)
  if (games && !r["manual"].isNull()) {
    Section s(sec, sec);
    if (fileExists(entryPath(s, id, "m/001.jpg"))) {
      JsonObject m = d["manual"].to<JsonObject>();
      m["label"] = ascii(r["manual"]["label"] | "Manual");
      m["pages"] = r["manual"]["pages"];
    }
  }
  serializeJson(d, out);
}

// ------------------------------------------------------------------ versions and letter files
struct Versions {
  long top = -1;
  std::map<std::string, long> keys;
};

void parseVersions(const char *t, Versions &v) {
  v.top = -1;
  v.keys.clear();
  bool first = true;
  for (const char *p = t; p && *p;) {
    const char *e = strchr(p, '\n');
    std::string l = e ? std::string(p, e - p) : std::string(p);
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    if (first) {
      v.top = atol(l.c_str());
      first = false;
    } else {
      size_t sp = l.find(' ');
      if (sp != std::string::npos && sp > 0) v.keys[l.substr(0, sp)] = atol(l.c_str() + sp + 1);
    }
    p = e ? e + 1 : nullptr;
  }
}

struct Line {
  uint16_t entry;
  long rev;
  const char *json;
  size_t len;
};

// "<entry> TAB <rev> TAB <record>" lines of a letter file (pointing into t, which is changed: line ends become 0)
void splitLines(char *t, std::vector<Line> &out) {
  for (char *p = t; p && *p;) {
    char *e = strchr(p, '\n');
    if (e) *e = 0;
    char *t1 = strchr(p, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : nullptr;
    if (t2) out.push_back({(uint16_t)atoi(p), atol(t1 + 1), t2 + 1, strlen(t2 + 1)});
    p = e ? e + 1 : nullptr;
  }
}

struct Had {
  long rev;
  std::string media, machine, idx;
};

// what this screen had: rev, pictures ("media"), machine, and its line in the section's index
Had hadOf(const char *sec, const Line &l) {
  JsonDocument d;
  deserializeJson(d, l.json, l.len);
  JsonObjectConst r = d.as<JsonObjectConst>();
  Had h{l.rev, "", sv(r["machine"]), idxLine(sec, l.entry, r)};
  serializeJson(r["media"], h.media);
  return h;
}

struct Push {
  std::string section;
  uint16_t entry;
  std::string folder, machine;
};
std::vector<Push> pushes;  // machines chosen only on this screen: into the list after the copy

std::string letterPath(const std::string &sec, char c) { return LOC + "/" + sec + "/" + c + ".txt"; }
const char *LETTERS = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_";

// the first copy: every machine chosen on this screen before the list existed goes into it, when the list has none
void collectLocalChoices(JsonDocument &ov) {
  if (ov.as<JsonObject>().size() == 0) return;
  for (int si = 1; si < 4; si++)
    for (const char *c = LETTERS; *c; c++) {
      size_t len;
      char *t = slurp(letterPath(DIRS[si], *c).c_str(), len);
      if (!t) continue;
      std::vector<Line> lines;
      splitLines(t, lines);
      for (const Line &l : lines) {
        JsonDocument f, d;
        f["key"] = true;
        f["machine"] = true;
        f["folder"] = true;
        deserializeJson(d, l.json, l.len, DeserializationOption::Filter(f));
        const char *key = d["key"] | "";
        const char *mine = ov[key] | (const char *)nullptr;
        if (mine && d["machine"].isNull()) pushes.push_back({DIRS[si], l.entry, sv(d["folder"]), mine});
      }
      free(t);
    }
}

void fetchPictures(const char *sec, uint16_t id, JsonObjectConst media) {
  char base[40];
  snprintf(base, sizeof base, "media/%s/%02u/%u/", sec, id / 100, id);
  Section s(sec, sec);
  Buf b;
  for (JsonVariantConst n : media["screen"].as<JsonArrayConst>()) {
    const char *name = n | "";
    const char *ext = !strcmp(name, "cover-l.jpg") ? ".cvh" : !strcmp(name, "shot-l.jpg") ? ".sch" : nullptr;
    bool icon = !strcmp(name, "icon-l.565");
    if (!ext && !icon) continue;
    if (remoteRead(std::string(base) + name, b) != RD_OK) continue;
    if (icon) {
      if (b.n == ICON_BYTES) writeIcon(sec, id, b.p, b.n);
    } else
      writeFile(entryPath(s, id, ext), b.p, b.n);
  }
}

// the games changed since version 1: their files made again by this port (as the small screens' upgrade)
void rewriteChangedGames(JsonDocument &sys) {
  Section s("games", "games");
  for (const char *c = LETTERS; *c; c++) {
    size_t len;
    char *t = slurp(letterPath("games", *c).c_str(), len);
    if (!t) continue;
    std::vector<Line> lines;
    splitLines(t, lines);
    for (const Line &l : lines) {
      if (l.rev <= 1) continue;
      JsonDocument d;
      if (deserializeJson(d, l.json, l.len)) continue;
      std::string j;
      detailJson("games", l.entry, d.as<JsonObjectConst>(), sys, j);
      writeFile(entryPath(s, l.entry, ".json"), j.data(), j.size());
    }
    free(t);
  }
}

bool rebuildIndex(int si) {  // true if the index changed (the section needs reloading)
  const char *sec = DIRS[si];
  struct Row {
    std::string folder, low, line;
    uint16_t id;
  };
  std::vector<Row> rows;
  for (const char *c = LETTERS; *c; c++) {
    size_t len;
    char *t = slurp(letterPath(sec, *c).c_str(), len);
    if (!t) continue;
    std::vector<Line> lines;
    splitLines(t, lines);
    for (const Line &l : lines) {
      JsonDocument d;
      if (deserializeJson(d, l.json, l.len)) continue;
      JsonObjectConst r = d.as<JsonObjectConst>();
      std::string low = ascii(r["title"] | "");
      std::transform(low.begin(), low.end(), low.begin(), [](unsigned char ch) { return (char)tolower(ch); });
      rows.push_back({sv(r["folder"]), low, idxLine(sec, l.entry, r), l.entry});
    }
    free(t);
  }
  bool wb = !strcmp(sec, "workbench"), demos = !strcmp(sec, "demos");
  std::sort(rows.begin(), rows.end(), [wb, demos](const Row &a, const Row &b) {
    if (wb) return a.id < b.id;  // the Workbench set-ups in their own order
    if (a.folder != b.folder) return a.folder < b.folder;
    if (demos) return a.id < b.id;  // the demos catalogue's order (numbers are its positions)
    return a.low < b.low;
  });
  Buf out;
  for (const Row &r : rows) {
    out.add(r.line.data(), r.line.size());
    out.add("\n", 1);
  }
  std::string ipath = LAUNCH + "/" + sec + ".idx";
  size_t len = 0;
  char *was = slurp(ipath.c_str(), len);
  bool same = was && len == out.n && (out.n == 0 || !memcmp(was, out.p, out.n));
  free(was);
  if (same) return false;  // nothing the list page shows changed: not reloaded
  writeFile(ipath, out.p ? out.p : "", out.n);
  printf("libsync: %s.idx made again, %u titles\n", sec, (unsigned)rows.size());
  return true;
}

// what one sync changes, gathered over its letter files
struct Ctx {
  JsonDocument &sys;
  JsonDocument &ov;
  bool ovChanged;
  int written;
  uint8_t mask;
};

// a letter file as the list has it now (content: its new text): each title whose rev changed gets its detail file, its
// machine and (if its media changed) its pictures; the section's index is marked when a title came, went or its line
// changed. The copy of the letter file is written last.
void processLetter(const std::string &key, Buf &content, Ctx &c) {
  std::string sec = key.substr(0, key.find('/'));
  int si = -1;
  for (int i = 0; i < 4; i++)
    if (sec == DIRS[i]) si = i;
  if (si < 0) return;
  std::string path = LOC + "/" + key + ".txt";
  std::map<uint16_t, Had> old;  // what this screen had
  bool hadFile = false;
  size_t len;
  if (char *t = slurp(path.c_str(), len)) {
    hadFile = true;
    std::vector<Line> lines;
    splitLines(t, lines);
    for (const Line &l : lines) old[l.entry] = hadOf(sec.c_str(), l);
    free(t);
  }
  Buf copy;
  copy.add(content.p, content.n);
  std::vector<Line> lines;
  splitLines(content.p, lines);
  Section s(sec.c_str(), sec.c_str());
  bool idxChanged = !hadFile || lines.size() != old.size();
  for (const Line &l : lines) {
    auto o = old.find(l.entry);
    if (o == old.end()) idxChanged = true;
    std::string jpath = entryPath(s, l.entry, ".json");
    if (o != old.end() && o->second.rev == l.rev && fileExists(jpath)) continue;  // unchanged
    if (!hadFile && l.rev == 1 && fileExists(jpath)) continue;  // as made with this screen's card (version 1)
    JsonDocument d;
    if (deserializeJson(d, l.json, l.len)) continue;
    JsonObjectConst r = d.as<JsonObjectConst>();
    if (o != old.end() && idxLine(sec.c_str(), l.entry, r) != o->second.idx) idxChanged = true;
    std::string j;
    detailJson(sec.c_str(), l.entry, r, c.sys, j);
    writeFile(jpath, j.data(), j.size());
    if (si != 0) {
      std::string key2 = sv(r["key"]);
      const char *m = r["machine"] | (const char *)nullptr;
      const char *was = c.ov[key2] | (const char *)nullptr;
      // copies: ArduinoJson keeps a const char* as a pointer, and these point into the record (freed next)
      if (m && (!was || strcmp(m, was))) {
        c.ov[key2] = std::string(m);
        c.ovChanged = true;
      } else if (!m && was) {
        if (o != old.end() && !o->second.machine.empty()) {  // cleared elsewhere
          c.ov.remove(key2);
          c.ovChanged = true;
        } else
          pushes.push_back({sec, l.entry, sv(r["folder"]), was});  // chosen only here
      }
    }
    std::string media;
    serializeJson(r["media"], media);
    // another title under the number (a copy of another system's list): the pictures' names say nothing
    if (o == old.end() || o->second.media != media || !hadFile || idxLine(sec.c_str(), l.entry, r) != o->second.idx) fetchPictures(sec.c_str(), l.entry, r["media"]);
    c.written++;
    xSemaphoreTake(mu_, portMAX_DELAY);  // an open page of it is shown again (libsyncTakeTitles)
    if (titles_.size() < 64) titles_.push_back(((uint32_t)si << 16) | l.entry);
    xSemaphoreGive(mu_);
  }
  if (c.ovChanged) {  // the machine choices before the copy: a sync cut off after the copy (version.txt not yet
    std::string o;    // written) skips this letter file next time, and its choices were lost (2026-12-08: Alien
    serializeJson(c.ov, o);  // Inspiration stayed A500 on this screen)
    writeFile(LAUNCH + "/overrides.json", o.data(), o.size());
  }
  writeFile(path, copy.p, copy.n);
  if (idxChanged) c.mask |= 1 << si;
}

// The quick way, when only a few titles changed since this screen's copy: the new lines of the Pico's changes.log
// (from where this screen got to, kept in log.off) name them, and each comes alone with "lib get", patched into the
// screen's copy of its letter file. False (nothing changed here) when the log does not account for every version in
// between, there are many changes, or a read fails: the caller then copies the whole letter files.
const size_t QUICK_MAX = 24;

bool quickSync(const Versions &remote, const Versions &local, Ctx &c, size_t &logEnd) {
  size_t len;
  char *t = slurp((LOC + "/log.off").c_str(), len);
  if (!t) return false;
  size_t from = strtoul(t, nullptr, 10);
  free(t);
  Buf log;
  size_t total = 0;
  if (remoteRead("changes.log", log, from, &total) != RD_OK) return false;
  logEnd = total;
  std::vector<std::string> keys;  // the letter files changed, in order
  std::vector<std::pair<std::string, uint16_t>> titles;
  std::set<long> seen;                      // a set: a screen far behind has thousands (a vector + find took
                                            // ~30 s and the task watchdog restarted the screen, 2026-12-13)
  for (char *p = log.p; p && *p;) {
    char *e = strchr(p, '\n');
    if (e) *e = 0;
    long v;
    char op[8], key[16];
    unsigned e2;
    if (sscanf(p, "%ld %7s %15s %u", &v, op, key, &e2) == 4 && v > local.top && v <= remote.top) {
      seen.insert(v);
      if (!strcmp(key, "system")) {  // system.json: syncOnce reads it
        p = e ? e + 1 : nullptr;
        continue;
      }
      if (std::find(keys.begin(), keys.end(), std::string(key)) == keys.end()) keys.push_back(key);
      std::pair<std::string, uint16_t> tk(key, (uint16_t)e2);
      if (std::find(titles.begin(), titles.end(), tk) == titles.end()) titles.push_back(tk);
    if (titles.size() > QUICK_MAX) return false;   // many changes: the slow way, no need to count them all
    }
    p = e ? e + 1 : nullptr;
  }
  if ((long)seen.size() != remote.top - local.top || titles.size() > QUICK_MAX) return false;
  for (const std::string &key : keys)  // only letter files this screen has a copy of
    if (!fileExists(LOC + "/" + key + ".txt")) return false;
  std::map<std::string, std::map<uint16_t, std::string>> now;  // key -> entry -> its line ("" = not there)
  for (const auto &tk : titles) {
    std::string sec = tk.first.substr(0, tk.first.find('/'));
    char letter = tk.first.back();
    std::vector<std::string> lines;
    std::string err;
    if (!picoCmd("lib get " + sec + "/" + std::to_string(tk.second) + " " + letter, lines, err, 10000)) return false;
    std::string want = std::to_string(tk.second) + "\t", got;
    bool answered = false;
    for (const std::string &l : lines) {
      if (l.rfind(want, 0) == 0) {
        size_t js = l.find('\t', want.size());
        JsonDocument d;
        if (js == std::string::npos || deserializeJson(d, l.c_str() + js + 1)) return false;  // spoilt: the slow way
        got = l;
        answered = true;
      } else if (l.find("ERROR: not found") != std::string::npos)
        answered = true;
    }
    if (!answered) return false;
    now[tk.first][tk.second] = got;
  }
  // the screen's copies patched: a changed title's line replaced (or added), a gone one left out
  for (const std::string &key : keys) {
    std::string path = LOC + "/" + key + ".txt";
    char *old = slurp(path.c_str(), len);
    if (!old) return false;
    std::map<uint16_t, std::string> &mine = now[key];
    Buf content;
    for (char *p = old; p && *p;) {
      char *e = strchr(p, '\n');
      size_t n = e ? (size_t)(e - p) : strlen(p);
      uint16_t entry = (uint16_t)atoi(p);
      auto m = mine.find(entry);
      if (m == mine.end()) {
        content.add(p, n);
        content.add("\n", 1);
      } else if (!m->second.empty()) {
        content.add(m->second.data(), m->second.size());
        content.add("\n", 1);
        m->second.clear();
      }
      p = e ? e + 1 : nullptr;
    }
    free(old);
    for (auto &m : mine)  // new in this letter file: at its end, as the Pico puts them
      if (!m.second.empty()) {
        content.add(m.second.data(), m.second.size());
        content.add("\n", 1);
      }
    processLetter(key, content, c);
  }
  printf("libsync: quick: %u title(s) in %u letter file(s)\n", (unsigned)titles.size(), (unsigned)keys.size());
  return true;
}

// The copy's versions as version.txt has them ("<top>" then "<key> <version>" lines).
void writeVersions(const std::string &path, const Versions &v) {
  std::string o = std::to_string(v.top) + "\n";
  for (auto &kv : v.keys) o += kv.first + " " + std::to_string(kv.second) + "\n";
  writeFile(path, o.data(), o.size());
}

void syncOnce() {
  Buf b;
  ReadResult rr = remoteRead("version.txt", b);
  if (rr == RD_NOLIST || rr == RD_NOFILE) {
    active_ = false;
    return;
  }
  if (rr != RD_OK) return;
  active_ = true;
  Versions remote, local;
  parseVersions(b.p, remote);
  std::string vpath = LOC + "/version.txt", fpath = LOC + "/format.txt", remoteText(b.p);
  size_t len;
  if (char *t = slurp(vpath.c_str(), len)) {
    parseVersions(t, local);
    free(t);
  } else if (fileExists(vpath))
    return;  // there but not readable: not the same as no copy yet, which copies everything again
  bool upgrade = true;  // a copy an older port made (or none yet): upgraded once
  if (char *t = slurp(fpath.c_str(), len)) {
    upgrade = atoi(t) < FORMAT;
    free(t);
  } else if (fileExists(fpath))
    return;
  if (remote.top == local.top && remote.top >= 0 && !upgrade) return;
  printf("libsync: the list is at version %ld, this screen's copy at %ld%s\n", remote.top, local.top,
         upgrade ? " (the copy is upgraded too)" : "");

  JsonDocument sys;  // the system's machine set-up (machines, Play WHDLoad)
  std::string spath = LOC + "/system.json";
  // its version: version.txt's "system" line, since 'lib system' (2026-12-08); a change: read again, machines too
  long sysNow = remote.keys.count("system") ? remote.keys["system"] : 0;
  long sysHad = local.keys.count("system") ? local.keys["system"] : 0;
  if (!fileExists(spath) || remote.top < local.top || sysNow != sysHad) {
    if (remoteRead("system.json", b) == RD_OK) {
      writeFile(spath, b.p, b.n);
      system_ = true;
    } else if (sysNow != sysHad)
      return;  // not read: next time (version.txt is not written)
  }
  if (char *t = slurp(spath.c_str(), len)) {
    deserializeJson(sys, t, len);
    free(t);
  }
  JsonDocument ov;  // the machine chosen per game, as the list has it
  std::string opath = LAUNCH + "/overrides.json";
  if (char *t = slurp(opath.c_str(), len)) {
    deserializeJson(ov, t, len);
    free(t);
  } else if (fileExists(opath))
    return;  // written back below: never from an unread one
  Ctx c{sys, ov, false, 0, 0};
  // the sections whose index a cut-off sync still owes (pending.mask, written by the slow way below)
  std::string mpath = LOC + "/pending.mask";
  if (char *t = slurp(mpath.c_str(), len)) {
    c.mask |= (uint8_t)atoi(t);
    free(t);
  }
  size_t logEnd = 0;
  int letters = 0;
  bool quick = !upgrade && local.top > 0 && remote.top > local.top && quickSync(remote, local, c, logEnd);
  if (!quick) {
    // the slow way: every letter file whose version changed, whole (the log's end first, so the quick way can start
    // from there next time; a change made meanwhile makes it fall back once more, never miss anything)
    Buf none;
    remoteRead("changes.log", none, (size_t)-2, &logEnd);
    std::vector<std::string> todo;
    for (auto &kv : remote.keys)
      if (kv.first != "system" &&
          (!local.keys.count(kv.first) || local.keys[kv.first] != kv.second || remote.top < local.top))
        todo.push_back(kv.first);
    if (local.keys.empty())  // a first copy, or another system's before: letters the list doesn't have
      for (int i = 0; i < 4; i++)
        for (const char *l = LETTERS; *l; l++)
          if (!remote.keys.count(std::string(DIRS[i]) + "/" + *l) && fileExists(letterPath(DIRS[i], *l))) {
            remove(letterPath(DIRS[i], *l).c_str());
            c.mask |= 1 << i;
          }
    for (const std::string &key : todo) {
      setProgress("Updating titles " + std::to_string(++letters) + " of " + std::to_string(todo.size()));
      if (remoteRead(key + ".txt", b) != RD_OK) {
        printf("libsync: %s not read\n", key.c_str());
        return;
      }
      processLetter(key, b, c);
      // progress kept after each letter file (2026-12-13, as the S3 screens): a restart carries on from here. The
      // copy's top stays the old one, so the next sync takes the slow way again for the rest; their indexes are owed.
      local.keys[key] = remote.keys[key];
      writeVersions(vpath, local);
      std::string m = std::to_string(c.mask);
      writeFile(mpath, m.data(), m.size());
      printf("libsync: %s done (%d of %u), internal heap %u free, largest %u\n", key.c_str(), letters,
             (unsigned)todo.size(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    }
  }
  uint8_t mask = c.mask;
  if (upgrade) {  // format 2: demos in the catalogue's order, a game's manual in its file
    rewriteChangedGames(sys);
    mask = 0x0f;
  }
  for (int i = 0; i < 4; i++)
    if ((mask & (1 << i)) && rebuildIndex(i)) uiReloadSection(DIRS[i]);
  if (upgrade) collectLocalChoices(ov);
  if (c.ovChanged) {
    std::string o;
    serializeJson(ov, o);
    writeFile(opath, o.data(), o.size());
    machines_ = true;  // machine choices only: no page is left
  }
  writeFile(vpath, remoteText.data(), remoteText.size());  // last: a cut-off copy is done again
  writeFile(mpath, "0", 1);                                // the indexes are rebuilt: none owed
  if (logEnd) {
    std::string o = std::to_string(logEnd);
    writeFile(LOC + "/log.off", o.data(), o.size());
  }
  if (upgrade) {
    std::string f = std::to_string(FORMAT);
    writeFile(fpath, f.data(), f.size());
  }
  printf("libsync: version %ld, %s, %d title(s) written\n", remote.top,
         quick ? "quick" : (std::to_string(letters) + " letter file(s)").c_str(), c.written);
  setProgress("");
  std::vector<Push> todoPush;
  todoPush.swap(pushes);
  std::vector<std::string> seenP;
  for (const Push &p : todoPush) {
    std::string id = p.section + "/" + std::to_string(p.entry);
    if (std::find(seenP.begin(), seenP.end(), id) != seenP.end()) continue;
    seenP.push_back(id);
    printf("libsync: machine %s for %s (chosen on this screen) into the list\n", p.machine.c_str(), id.c_str());
    libsyncSetMachine(p.section.c_str(), p.entry, p.folder.c_str(), p.machine);
  }
}

// ------------------------------------------------------------------ a machine chosen here, into the list
void setMachine(const Op &op) {
  std::string path = letterPath(op.section, op.letter);
  size_t len;
  char *t = slurp(path.c_str(), len);
  if (!t) {
    setMessage("Machine kept on this screen only");
    return;
  }
  std::vector<Line> lines;
  splitLines(t, lines);
  std::string body, key, before, title;  // before: the machine the list has for it
  long rev = -1;
  for (const Line &l : lines) {
    if (l.entry != op.entry) continue;
    JsonDocument d;
    if (deserializeJson(d, l.json, l.len)) break;
    key = sv(d["key"]);
    before = sv(d["machine"]);
    title = ascii(d["title"] | "");
    if (op.profile[0]) d["machine"] = std::string(op.profile);
    else d.remove("machine");
    serializeJson(d, body);
    rev = l.rev;
    break;
  }
  free(t);
  if (rev < 0) {
    setMessage("Machine kept on this screen only");
    return;
  }
  char name[24];
  snprintf(name, sizeof name, "s%08lx.json", (unsigned long)esp_random());
  std::vector<std::string> lines2;
  std::string err;
  for (size_t off = 0; off < body.size(); off += WPIECE) {
    size_t n = std::min(WPIECE, body.size() - off);
    unsigned char b64[256];
    size_t olen = 0;
    mbedtls_base64_encode(b64, sizeof b64, &olen, (const unsigned char *)body.data() + off, n);
    b64[olen] = 0;
    lines2.clear();
    if (!picoCmd(std::string("lib write ") + name + " " + std::to_string(off) + " " + (const char *)b64, lines2, err)) {
      setMessage("Machine change for " + title + " failed: " + err);
      return;
    }
    bool ok = false;
    for (const std::string &l : lines2)
      if (l.find("OK ") != std::string::npos) ok = true;
    if (!ok) {
      setMessage("Machine change for " + title + " failed: not saved");
      return;
    }
  }
  lines2.clear();
  std::string cmd = std::string("lib put ") + op.section + "/" + std::to_string(op.entry) + " " + op.letter + " " +
                    std::to_string(rev) + " " + name;
  if (!picoCmd(cmd, lines2, err, 15000)) {
    setMessage("Machine change for " + title + " failed: " + err);
    return;
  }
  std::string r;
  for (const std::string &l : lines2)
    if (l.find("OK ") != std::string::npos || l.find("ERROR") != std::string::npos) r = l;
  printf("libsync: machine '%s' for %s/%u: %s\n", op.profile, op.section, op.entry, r.c_str());
  if (r.find("OK ") != std::string::npos) return;
  // refused: this screen's copy of the choice goes back to the list's at once (that title alone, lib get), so the
  // button shows the other device's machine with the message, and the refused one is never taken for a choice made
  // only here; the whole letter file follows in the read after
  std::string now = before;
  bool known = false;
  bool changed = r.find("CHANGED") != std::string::npos;
  if (changed) {
    lines2.clear();
    std::string want = std::to_string(op.entry) + "\t";
    if (picoCmd(std::string("lib get ") + op.section + "/" + std::to_string(op.entry) + " " + op.letter, lines2, err,
                10000))
      for (const std::string &l : lines2) {
        size_t at = l.find(want);
        size_t js = at != std::string::npos ? l.find('\t', at + want.size()) : std::string::npos;
        if (js == std::string::npos) continue;
        JsonDocument d;
        if (deserializeJson(d, l.c_str() + js + 1)) continue;
        now = sv(d["machine"]);
        known = true;
      }
  }
  JsonDocument ov;
  std::string opath = LAUNCH + "/overrides.json";
  if (char *t2 = slurp(opath.c_str(), len)) {
    deserializeJson(ov, t2, len);
    free(t2);
  }
  if (!now.empty()) ov[key] = now;
  else ov.remove(key);
  std::string o;
  serializeJson(ov, o);
  writeFile(opath, o.data(), o.size());
  printf("libsync: refused; the list has '%s'%s\n", now.c_str(), known ? "" : " (as this screen last read it)");
  if (known) machines_ = true;
  else refused_ = true;
  setMessage("Machine change for " + title + " failed: " +
             (changed ? std::string("it was changed on another device") : std::string("not saved")));
}

// machine choices waiting to go: only the last one per title, once the taps have stopped for a moment
// ------------------------------------------------------------------ a slave update the Amiga finished, into the list
// (2026-12-08) The update floppy's done marker said so (the title page reads it, picofetch.cpp): the record's waiting
// "whd.update" becomes "whd.updated" (slave, from, to), as the web launcher's whd_update_state does, so no device
// offers it again. Nothing to do when the record has no waiting update (recorded already, by any device).
void recordWhdDone(const Op &op) {
  std::string path = letterPath(op.section, op.letter);
  size_t len;
  char *t = slurp(path.c_str(), len);
  if (!t) return;
  std::vector<Line> lines;
  splitLines(t, lines);
  std::string body, title;
  long rev = -1;
  for (const Line &l : lines) {
    if (l.entry != op.entry) continue;
    JsonDocument d;
    if (deserializeJson(d, l.json, l.len)) break;
    JsonObject w = d["whd"];
    if (w.isNull() || w["update"].isNull()) break;  // nothing waiting
    title = ascii(d["title"] | "");
    JsonDocument done;  // copies: the update is removed from d next
    JsonArray ups = done.to<JsonArray>();
    for (JsonObject s : w["update"]["slaves"].as<JsonArray>()) {
      JsonObject u = ups.add<JsonObject>();
      for (const char *k : {"slave", "from", "to"})
        if (!s[k].isNull()) u[k] = std::string(s[k] | "");
    }
    w.remove("update");
    w["updated"] = done.as<JsonArray>();
    serializeJson(d, body);
    rev = l.rev;
    break;
  }
  free(t);
  if (rev < 0) return;
  char name[24];
  snprintf(name, sizeof name, "s%08lx.json", (unsigned long)esp_random());
  std::vector<std::string> lines2;
  std::string err, r;
  for (size_t off = 0; off < body.size(); off += WPIECE) {
    size_t n = std::min(WPIECE, body.size() - off);
    unsigned char b64[256];
    size_t olen = 0;
    mbedtls_base64_encode(b64, sizeof b64, &olen, (const unsigned char *)body.data() + off, n);
    b64[olen] = 0;
    lines2.clear();
    if (!picoCmd(std::string("lib write ") + name + " " + std::to_string(off) + " " + (const char *)b64, lines2, err))
      return;
    bool ok = false;
    for (const std::string &l : lines2)
      if (l.find("OK ") != std::string::npos) ok = true;
    if (!ok) return;
  }
  lines2.clear();
  std::string cmd = std::string("lib put ") + op.section + "/" + std::to_string(op.entry) + " " + op.letter + " " +
                    std::to_string(rev) + " " + name;
  if (!picoCmd(cmd, lines2, err, 15000)) return;
  for (const std::string &l : lines2)
    if (l.find("OK ") != std::string::npos || l.find("ERROR") != std::string::npos) r = l;
  printf("libsync: slave update of %s/%u recorded: %s\n", op.section, (unsigned)op.entry, r.c_str());
  if (r.find("OK ") != std::string::npos) setMessage("Slave update of " + title + " recorded");
  // refused (changed elsewhere first): the read that follows brings the list's record; the page asks again later
}

// ------------------------------------------------------------------ a title's drives and disk plan, into the list
// (2026-12-14, as web/server.py set_title_drives / set_title_plan and esp32/src/libsync.cpp setDrives): the record's
// "drives" (1-4) and "plan" (per drive a disk index, -1 empty, or the name of one of My disks); none = the default.
void setDrives(const Op &op) {
  std::string path = letterPath(op.section, op.letter);
  size_t len;
  char *t = slurp(path.c_str(), len);
  if (!t) {
    setMessage("Drives not saved: the title is not in this screen's list");
    return;
  }
  std::vector<Line> lines;
  splitLines(t, lines);
  std::string body, title;
  long rev = -1;
  for (const Line &l : lines) {
    if (l.entry != op.entry) continue;
    JsonDocument d;
    if (deserializeJson(d, l.json, l.len)) break;
    title = ascii(d["title"] | "");
    if (op.drives >= 1 && op.drives <= 4) d["drives"] = op.drives;
    else d.remove("drives");
    JsonDocument p;
    if (op.plan[0] && !deserializeJson(p, op.plan) && p.is<JsonArray>()) d["plan"] = p.as<JsonArray>();
    else d.remove("plan");
    serializeJson(d, body);
    rev = l.rev;
    break;
  }
  free(t);
  if (rev < 0) {
    setMessage("Drives not saved: the title is not in this screen's list");
    return;
  }
  char name[24];
  snprintf(name, sizeof name, "s%08lx.json", (unsigned long)esp_random());
  std::vector<std::string> lines2;
  std::string err, r;
  for (size_t off = 0; off < body.size(); off += WPIECE) {
    size_t n = std::min(WPIECE, body.size() - off);
    unsigned char b64[256];
    size_t olen = 0;
    mbedtls_base64_encode(b64, sizeof b64, &olen, (const unsigned char *)body.data() + off, n);
    b64[olen] = 0;
    lines2.clear();
    bool sent = picoCmd(std::string("lib write ") + name + " " + std::to_string(off) + " " + (const char *)b64, lines2, err);
    bool ok = false;
    for (const std::string &l : lines2)
      if (l.find("OK ") != std::string::npos) ok = true;
    if (!sent || !ok) {
      setMessage("Drives for " + title + " not saved" + (err.empty() ? std::string() : ": " + err));
      return;
    }
  }
  lines2.clear();
  std::string cmd = std::string("lib put ") + op.section + "/" + std::to_string(op.entry) + " " + op.letter + " " +
                    std::to_string(rev) + " " + name;
  if (!picoCmd(cmd, lines2, err, 15000)) {
    setMessage("Drives for " + title + " not saved: " + err);
    return;
  }
  for (const std::string &l : lines2)
    if (l.find("OK ") != std::string::npos || l.find("ERROR") != std::string::npos) r = l;
  printf("libsync: drives %d plan '%s' for %s/%u: %s\n", op.drives, op.plan, op.section, (unsigned)op.entry, r.c_str());
  if (r.find("OK ") == std::string::npos)
    setMessage("Drives for " + title + " not saved" +
               (r.find("CHANGED") != std::string::npos ? std::string(": it was changed on another device") : std::string()));
}

struct Pending {
  Op op;
  uint32_t at;
};
std::vector<Pending> pend_;  // under mu_
const uint32_t SETTLE_MS = 2500;

void task(void *) {
  Op op;
  for (;;) {
    bool got = xQueueReceive(q_, &op, pdMS_TO_TICKS(500)) == pdTRUE;
    std::vector<Op> ready;
    xSemaphoreTake(mu_, portMAX_DELAY);
    for (size_t i = 0; i < pend_.size();)
      if (millisNow() - pend_[i].at >= SETTLE_MS) {
        ready.push_back(pend_[i].op);
        pend_.erase(pend_.begin() + i);
      } else
        i++;
    xSemaphoreGive(mu_);
    {
    AmigaListGuard amiga;
    for (const Op &m : ready) setMachine(m);
    if (got && op.kind == 2) recordWhdDone(op);
    if (got && op.kind == 3) setDrives(op);
    if (!ready.empty() || (got && (op.kind == 0 || op.kind == 2 || op.kind == 3))) {
      syncOnce();
      multisyncCheck();  // the Acorns' list
      ftpClose();  // the Pico serves 3 FTP clients: none kept between syncs
      if (refused_) {
        refused_ = false;
        machines_ = true;
      }
    }
    }
    setProgress("");
    multisyncWork();  // the Acorns' changes and pictures, the C64's games
  }
}
}  // namespace

void libsyncBegin(bool run) {
  mu_ = xSemaphoreCreateMutex();
  if (!run) return;
  q_ = xQueueCreate(8, sizeof(Op));
  xTaskCreatePinnedToCore(task, "libsync", 16384, nullptr, 1, nullptr, 1);
}

void libsyncRequest() {
  if (!q_ || uxQueueMessagesWaiting(q_)) return;
  Op op = {};
  op.kind = 0;
  xQueueSend(q_, &op, 0);
}

std::vector<uint32_t> libsyncTakeTitles() {
  std::vector<uint32_t> t;
  if (!mu_) return t;
  xSemaphoreTake(mu_, portMAX_DELAY);
  t.swap(titles_);
  xSemaphoreGive(mu_);
  return t;
}

bool libsyncTakeMachines() {
  bool m = machines_;
  machines_ = false;
  return m;
}

bool libsyncTakeSystem() {
  bool s = system_;
  system_ = false;
  return s;
}

std::string libsyncTakeMessage() {
  if (!mu_) return "";
  xSemaphoreTake(mu_, portMAX_DELAY);
  std::string m = msg_;
  msg_.clear();
  xSemaphoreGive(mu_);
  return m;
}

std::string libsyncProgress() {
  if (!mu_) return "";
  xSemaphoreTake(mu_, portMAX_DELAY);
  std::string p = progress_;
  xSemaphoreGive(mu_);
  return p.empty() ? std::string(multisyncProgress()) : p;
}

bool libsyncActive() { return active_; }

void libsyncWhdDone(const char *section, uint16_t entry, const char *folder) {
  if (!q_ || !active_) return;
  Op op = {};
  op.kind = 2;
  snprintf(op.section, sizeof op.section, "%s", section);
  op.entry = entry;
  op.letter = folder && folder[0] ? (char)toupper((unsigned char)folder[0]) : '_';
  xQueueSend(q_, &op, 0);
}

void libsyncSetMachine(const char *section, uint16_t entry, const char *folder, const std::string &profile) {
  if (!q_) return;
  Op op = {};
  op.kind = 1;
  snprintf(op.section, sizeof op.section, "%s", section);
  op.entry = entry;
  op.letter = folder && folder[0] ? (char)toupper((unsigned char)folder[0]) : '_';
  snprintf(op.profile, sizeof op.profile, "%s", profile.c_str());
  xSemaphoreTake(mu_, portMAX_DELAY);
  bool found = false;
  for (Pending &p : pend_)
    if (p.op.entry == entry && !strcmp(p.op.section, op.section)) {
      p.op = op;
      p.at = millisNow();
      found = true;
    }
  if (!found) pend_.push_back({op, millisNow()});
  xSemaphoreGive(mu_);
}

void libsyncSetDrives(const char *section, uint16_t entry, const char *folder, int drives, const std::string &planJson) {
  if (!q_) return;
  Op op = {};
  op.kind = 3;
  snprintf(op.section, sizeof op.section, "%s", section);
  op.entry = entry;
  op.letter = folder && folder[0] ? (char)toupper((unsigned char)folder[0]) : '_';
  op.drives = (int8_t)drives;
  snprintf(op.plan, sizeof op.plan, "%s", planJson.c_str());
  xQueueSend(q_, &op, 0);
}
