// See newsystem.hpp. The title numbers are the same on every board, so the copies stay as a start: with every title's rev
// set to 0 the next sync looks at each one again, and pictures are only fetched where they differ.
#include "newsystem.hpp"

#include <stdio.h>
#include <dirent.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdcard.h"

namespace {
const char *ASK = SD_ROOT "/launcher/setup.txt", *MOVED = SD_ROOT "/launcher/moved.txt", *MOVED_IN = SD_ROOT "/launcher/moved-in.txt";
const char *COMPLETE = "complete.txt";  // in a system's folder: everything is in it
const std::string L = SD_ROOT "/launcher/", STORE = SD_ROOT "/systems/";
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

std::string text(const std::string &path) {
  std::string t;
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return t;
  char buf[256];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) t.append(buf, n);
  fclose(f);
  return t;
}

std::string folderOf(const std::string &ble) {  // letters and digits only, capitals
  std::string o;
  for (char c : ble)
    if (isalnum((unsigned char)c)) o += (char)toupper((unsigned char)c);
  return o.empty() ? "UNKNOWN" : o;
}

bool ends(const std::string &s, const char *e) { return s.size() >= strlen(e) && !s.compare(s.size() - strlen(e), strlen(e), e); }

// this screen's own, whatever the system: stays in /launcher
bool stays(const std::string &n) { return !n.compare(0, 5, "wifi.") || n == "setup.txt" || n == "moved.txt" || n == "moved-in.txt"; }

// the other system's choices, and what a board may not have at all: not for a new system's start
bool notCopied(const std::string &n) {
  for (const char *x : {"overrides.json", "favorites.txt", "acorn-changes.json", "whdupdated.txt", "c64", "c64.txt", "c64.idx", "c64.ich",
                        "c64.icp", "beeb.idx", "electron.idx", "atom.idx", "disks.idx", "complete.txt"})
    if (n == x) return true;
  return stays(n) || ends(n, ".old");
}

bool names(const std::string &dir, std::vector<std::string> &v) {  // all first: no folder stays open meanwhile
  DIR *d = opendir(dir.c_str());
  if (!d) return false;
  while (dirent *e = readdir(d))
    if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) v.push_back(e->d_name);
  closedir(d);
  return true;
}

struct Copy {
  void (*say)(const char *);
  int files = 0;
  std::vector<char> buf = std::vector<char>(32768);

  bool file(const std::string &a, const std::string &b, long size) {
    struct stat st;
    if (stat(b.c_str(), &st) == 0 && (long)st.st_size == size) return true;  // there since a start that was cut off
    std::string tmp = b + ".tmp";
    FILE *r = fopen(a.c_str(), "rb");
    if (!r) return false;
    FILE *w = fopen(tmp.c_str(), "wb");
    bool ok = w != nullptr;
    long done = 0;
    for (size_t n; ok && (n = fread(buf.data(), 1, buf.size(), r)) > 0; done += n) ok = fwrite(buf.data(), 1, n, w) == n;
    fclose(r);
    if (w) ok = fclose(w) == 0 && ok;
    ok = ok && done == size;
    if (ok) {
      remove(b.c_str());
      ok = rename(tmp.c_str(), b.c_str()) == 0;
    }
    if (!ok) remove(tmp.c_str());
    return ok;
  }

  bool tree(const std::string &a, const std::string &b, bool top) {
    std::vector<std::string> v;
    if (!names(a, v)) return false;
    mkdir(b.c_str(), 0775);
    for (const std::string &n : v) {
      if ((top && notCopied(n)) || ends(n, ".tmp")) continue;
      std::string p = a + "/" + n;
      struct stat st;
      if (stat(p.c_str(), &st) != 0) return false;
      if (S_ISDIR(st.st_mode) ? !tree(p, b + "/" + n, false) : !file(p, b + "/" + n, (long)st.st_size)) {
        ESP_LOGE(TAG, "not copied: %s", p.c_str());
        return false;
      }
      if (++files % 50 == 0) {
        char t[120];
        snprintf(t, sizeof t, "First time with this system:\ncopying titles and pictures\n%d files", files);
        say(t);
        vTaskDelay(1);
      }
    }
    return true;
  }
};

// a copy as a new system's start: every list is read and every title looked at again
void asNew(const std::string &to) {
  for (const char *dir : {"lib", "acorn"}) {
    std::string d = to + dir + "/";
    for (const char *n : {"version.txt", "log.off", "pending.mask", "system.json", "pictures.txt"}) remove((d + n).c_str());
    for (const char *sec : {"workbench", "games", "demos", "utils", "beeb", "electron", "atom", "disks"})
      for (const char *c = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_"; *c; c++) zeroRevs(d + sec + "/" + *c + ".txt");
  }
}

bool moveAll(const std::string &a, const std::string &b) {  // by renaming, so at once whatever the size
  std::vector<std::string> v;
  mkdir(b.c_str(), 0775);
  if (!names(a, v)) return false;
  for (const std::string &n : v)
    if (!stays(n) && rename((a + "/" + n).c_str(), (b + "/" + n).c_str()) != 0) {
      ESP_LOGE(TAG, "not moved: %s/%s", a.c_str(), n.c_str());
      return false;
    }
  return true;
}
}  // namespace

bool newSystemAsked() { return there(ASK); }
bool newSystemAsk() { return put(ASK); }
void newSystemCancel() { remove(ASK); }

bool newSystemKept(const std::string &ble) { return there(STORE + folderOf(ble) + "/" + COMPLETE); }

bool newSystemMoved(const std::string &oldBle, const std::string &newBle) {
  remove(MOVED_IN);
  remove(MOVED);
  if (folderOf(oldBle) == folderOf(newBle)) return true;  // the same one again: nothing to change over
  FILE *f = fopen(MOVED, "wb");
  if (!f) return false;
  bool ok = fprintf(f, "%s %s\n", oldBle.empty() ? "-" : oldBle.c_str(), newBle.c_str()) > 0;
  return fclose(f) == 0 && ok;
}

bool newSystemPrepare(void (*say)(const char *)) {
  std::string line = text(MOVED);
  if (line.empty()) return true;
  char was[24] = "", now[24] = "";
  if (sscanf(line.c_str(), "%23s %23s", was, now) != 2 || text(L + "wifi.json").find(now) == std::string::npos) {
    remove(MOVED);  // cut off before the new wifi.json was written: still the old system's screen
    return true;
  }
  const std::string from = STORE + folderOf(was), to = STORE + folderOf(now);
  ESP_LOGI(TAG, "from %s to %s", from.c_str(), to.c_str());
  mkdir(SD_ROOT "/systems", 0775);
  if (!there(MOVED_IN)) {
    if (!there(to + "/" + COMPLETE)) {
      Copy c{say};
      if (!c.tree(SD_ROOT "/launcher", to, true)) return false;
      asNew(to + "/");
      if (!put((to + "/" + COMPLETE).c_str())) return false;
      ESP_LOGI(TAG, "%d files copied for the new system", c.files);
    }
    say("Changing system...");
    if (!moveAll(SD_ROOT "/launcher", from) || !put((from + "/" + COMPLETE).c_str()) || !put(MOVED_IN)) return false;
  }
  if (!moveAll(to, SD_ROOT "/launcher")) return false;
  rmdir(to.c_str());
  remove((L + COMPLETE).c_str());  // it came along; only a waiting system has it
  remove(MOVED);     // last but one: without it moved-in.txt means nothing (newSystemMoved removes it too)
  remove(MOVED_IN);
  return true;
}

void acornPicturesAgain() {
  const char *mark = SD_ROOT "/launcher/pictures-again.txt";
  if (there(mark)) return;
  remove(SD_ROOT "/launcher/acorn/pictures.txt");
  put(mark);
}
