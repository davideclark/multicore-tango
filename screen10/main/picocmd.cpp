#include "picocmd.hpp"

#include <stdlib.h>
#include <string.h>

#include "ble.h"
#include "net.h"
#include "pico.h"
#include "shared.hpp"

static std::string trim(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t')) a++;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) b--;
  return s.substr(a, b - a);
}

static void lineThunk(const char *l, void *ctx) { (*static_cast<const LineFn *>(ctx))(l); }

static bool send(const std::string &line, std::vector<std::string> &lines, std::string &err, uint32_t timeoutMs,
                 const LineFn &onLine) {
  constexpr size_t REPLY = 8192;
  char *reply = (char *)malloc(REPLY);
  char e[200];
  lines.clear();
  if (!reply) {
    err = "out of memory";
    return false;
  }
  bool ok = onLine ? pico_command_lines(line.c_str(), reply, REPLY, e, sizeof e, timeoutMs, lineThunk,
                                        const_cast<LineFn *>(&onLine))
                   : pico_command(line.c_str(), reply, REPLY, e, sizeof e, timeoutMs);
  if (ok) {
    for (char *p = reply; *p;) {
      char *nl = strchr(p, '\n');
      std::string l = trim(nl ? std::string(p, nl - p) : std::string(p));
      if (!l.empty()) lines.push_back(l);
      if (!nl) break;
      p = nl + 1;
    }
    err.clear();
  } else {
    err = e;
  }
  free(reply);
  return ok;
}

bool picoCmd(const std::string &line, std::vector<std::string> &lines, std::string &err, uint32_t timeoutMs,
             const LineFn &onLine) {
  lines.clear();
  pico_lock();
  err = machinesRefuse(line);  // not for the machine that runs: nothing is sent
  bool ok = err.empty() && send(line, lines, err, timeoutMs, onLine);
  pico_unlock();
  return ok;
}

bool picoAvailable() { return ble_ready() || net_up(); }

void picoClose() { pico_close(); }
