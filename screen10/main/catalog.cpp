#include "catalog.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include <SD.h>

char *slurp(const char *path, size_t &len) {
  FILE *f = fopen(sdPath(path).c_str(), "rb");
  if (!f) return nullptr;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *b = n >= 0 ? (char *)heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM) : nullptr;
  if (b) {
    len = fread(b, 1, n, f);
    b[len] = 0;
  }
  fclose(f);
  return b;
}

bool fileExists(const std::string &path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}

String entryPath(const Section &s, uint16_t id, const char *ext) {
  char p[80];
  snprintf(p, sizeof p, SD_ROOT "/launcher/%s/%02u/%04u%s", s.dir, id / 100, id, ext);
  return p;
}

bool loadSection(Section &s) {
  s.entries.clear();
  free(s.buf);
  size_t len;
  s.buf = slurp((std::string(SD_ROOT "/launcher/") + s.dir + ".idx").c_str(), len);
  if (!s.buf) return false;
  // id TAB title TAB flags TAB disks TAB folder [TAB subtitle], one entry per line
  for (char *p = s.buf; *p;) {
    char *eol = strchr(p, '\n');
    if (eol) *eol = 0;
    char *f[6] = {p, nullptr, nullptr, nullptr, nullptr, nullptr};
    int n = 1;
    for (char *q = p; n < 6 && (q = strchr(q, '\t'));) {
      *q++ = 0;
      f[n++] = q;
    }
    if (n >= 5) s.entries.push_back({(uint16_t)atoi(f[0]), f[1], f[2], (uint16_t)atoi(f[3]), f[4], f[5] ? f[5] : ""});
    if (!eol) break;
    p = eol + 1;
  }
  return true;
}
