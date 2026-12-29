#include "picofavs.hpp"

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "picocmd.hpp"
#include "sdcard.h"

namespace {
const char *LOCAL = SD_ROOT "/launcher/favorites.txt";
const char *LOCAL_TMP = SD_ROOT "/launcher/favorites.tmp";

struct Op {
  char title[24];
  int8_t kind;  // 0 read the list, 1 add, 2 remove
};

SemaphoreHandle_t lock_;
QueueHandle_t queue_;
std::vector<std::string> favs_;
bool loaded_ = false, changed_ = false, local_ = false;
std::string message_;

// a title as the Pico names it: <section>/<number>, e.g. games/1583
bool isTitle(const std::string &t) {
  size_t slash = t.find('/');
  if (slash == std::string::npos || slash == 0 || slash == t.size() - 1) return false;
  for (size_t i = 0; i < t.size(); i++)
    if (i < slash ? !(t[i] >= 'a' && t[i] <= 'z') : i > slash && !(t[i] >= '0' && t[i] <= '9')) return false;
  return true;
}

std::string trim(std::string s) {
  while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
  size_t i = 0;
  while (i < s.size() && isspace((unsigned char)s[i])) i++;
  return s.substr(i);
}

void readLocal(std::vector<std::string> &out) {
  FILE *f = fopen(LOCAL, "r");
  if (!f) return;
  char line[64];
  while (fgets(line, sizeof line, f)) {
    std::string t = trim(line);
    if (isTitle(t)) out.push_back(t);
  }
  fclose(f);
}

void writeLocal(const std::vector<std::string> &v) {
  FILE *f = fopen(LOCAL_TMP, "w");
  if (!f) return;
  for (const std::string &s : v) fprintf(f, "%s\n", s.c_str());
  fclose(f);
  remove(LOCAL);
  rename(LOCAL_TMP, LOCAL);
}

bool unknown(const std::vector<std::string> &lines) {
  for (const std::string &l : lines)
    if (l.find("unknown command") != std::string::npos) return true;
  return false;
}

void doFetch() {
  std::vector<std::string> lines, got;
  std::string err;
  if (!picoCmd("fav", lines, err)) return;  // no answer: keep what is known
  bool loc = unknown(lines);
  if (loc) readLocal(got);
  else
    for (const std::string &l : lines) {
      // "fav games/1583"; picoCmd() takes "fav" off the front as if it were our echo, so also bare
      std::string t = trim(startsWith(l, "fav ") ? l.substr(4) : l);
      if (isTitle(t)) got.push_back(t);
    }
  if (!loc) {  // the Acorns' (none on a board without them)
    if (!picoCmd("fav acorn", lines, err)) return;
    for (const std::string &l : lines) {
      std::string t = trim(l);
      while (startsWith(t, "fav ") || startsWith(t, "acorn ")) t = trim(t.substr(t.find(' ') + 1));
      if (isTitle(t)) got.push_back(t);
    }
  }
  xSemaphoreTake(lock_, portMAX_DELAY);
  local_ = loc;
  if (got != favs_ || !loaded_) changed_ = true;
  favs_ = got;
  loaded_ = true;
  xSemaphoreGive(lock_);
}

void doSet(const Op &op) {
  std::string title(op.title);
  bool on = op.kind == 1;
  xSemaphoreTake(lock_, portMAX_DELAY);
  bool loc = local_;
  xSemaphoreGive(lock_);
  bool ok = true;
  std::string why;
  if (!loc) {
    std::vector<std::string> lines;
    ok = picoCmd(std::string("fav ") + (on ? "add " : "remove ") + title, lines, why);
    if (ok && unknown(lines)) loc = true;  // an older Pico: kept on this screen from now on
    else if (ok)
      for (const std::string &l : lines)
        if (startsWith(l, "ERROR")) ok = false, why = l;
  }
  xSemaphoreTake(lock_, portMAX_DELAY);
  if (loc) {
    local_ = true;
    writeLocal(favs_);  // the list as shown, this change included
  } else if (!ok) {     // refused or no answer: put it back
    auto it = std::find(favs_.begin(), favs_.end(), title);
    if (on && it != favs_.end()) favs_.erase(it);
    if (!on && it == favs_.end()) favs_.push_back(title);
    changed_ = true;
    message_ = "Favourite not saved: " + (why.empty() ? std::string("no answer") : why);
  }
  xSemaphoreGive(lock_);
}

void worker(void *) {
  Op op;
  for (;;) {
    if (xQueueReceive(queue_, &op, portMAX_DELAY) != pdTRUE) continue;
    if (op.kind == 0) doFetch();
    else doSet(op);
    if (!uxQueueMessagesWaiting(queue_)) picoClose();  // free the Pico's single slot when idle
  }
}

bool start() {
  if (!lock_) {
    lock_ = xSemaphoreCreateMutex();
    queue_ = xQueueCreate(16, sizeof(Op));
    if (!lock_ || !queue_ || xTaskCreate(worker, "favs", 6144, nullptr, 2, nullptr) != pdPASS) return false;
  }
  return true;
}
}  // namespace

void favsFetch() {
  if (!start()) return;
  Op op{};
  op.kind = 0;
  xQueueSend(queue_, &op, 0);
}

bool favsLoaded() {
  if (!lock_) return false;
  xSemaphoreTake(lock_, portMAX_DELAY);
  bool l = loaded_;
  xSemaphoreGive(lock_);
  return l;
}

bool favsChanged() {
  if (!lock_) return false;
  xSemaphoreTake(lock_, portMAX_DELAY);
  bool c = changed_;
  changed_ = false;
  xSemaphoreGive(lock_);
  return c;
}

bool isFav(const std::string &title) {
  if (!lock_) return false;
  xSemaphoreTake(lock_, portMAX_DELAY);
  bool f = std::find(favs_.begin(), favs_.end(), title) != favs_.end();
  xSemaphoreGive(lock_);
  return f;
}

void favSet(const std::string &title, bool on) {
  if (!start() || title.size() >= sizeof(Op::title)) return;
  xSemaphoreTake(lock_, portMAX_DELAY);
  auto it = std::find(favs_.begin(), favs_.end(), title);
  if (on && it == favs_.end()) favs_.push_back(title);
  if (!on && it != favs_.end()) favs_.erase(it);
  changed_ = true;
  xSemaphoreGive(lock_);
  Op op{};
  strncpy(op.title, title.c_str(), sizeof(op.title) - 1);
  op.kind = on ? 1 : 2;
  xQueueSend(queue_, &op, 0);
}

std::string favsTakeMessage() {
  if (!lock_) return "";
  xSemaphoreTake(lock_, portMAX_DELAY);
  std::string m = message_;
  message_.clear();
  xSemaphoreGive(lock_);
  return m;
}
