#include "ftpget.hpp"
#include <esp_log.h>
#include <esp_timer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "pico.h"

static const char *TAG = "ftpget";
static int cs = -1;              // the control connection
static int64_t noFtpUntil = 0;   // after a failed connect: plain `lib read` until then (us)
static char line[512];

static void setTimeouts(int s, int sec) {
  struct timeval tv = {.tv_sec = sec, .tv_usec = 0};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

// One reply line, without CR/LF; false on a timeout or a closed connection.
static bool readLine() {
  size_t n = 0;
  for (;;) {
    char c;
    int r = recv(cs, &c, 1, 0);
    if (r <= 0) return false;
    if (c == '\n') break;
    if (c != '\r' && n < sizeof line - 1) line[n++] = c;
  }
  line[n] = 0;
  return true;
}

// The reply's code (multi-line replies "211-..." read to their last line "211 ..."); -1 on failure.
static int reply() {
  if (!readLine()) return -1;
  if (strlen(line) < 3) return -1;
  int code = atoi(line);
  if (line[3] == '-') {
    char end[5];
    snprintf(end, sizeof end, "%.3s ", line);
    do {
      if (!readLine()) return -1;
    } while (strncmp(line, end, 4) != 0);
  }
  return code;
}

static int command(const char *fmt, const char *arg = nullptr) {
  char out[300];
  int n = arg ? snprintf(out, sizeof out, fmt, arg) : snprintf(out, sizeof out, "%s", fmt);
  if (n <= 0 || n >= (int)sizeof out - 2) return -1;
  strcat(out, "\r\n");
  if (send(cs, out, strlen(out), 0) != (int)strlen(out)) return -1;
  return reply();
}

void ftpClose() {
  if (cs >= 0) {
    send(cs, "QUIT\r\n", 6, 0);
    close(cs);
    cs = -1;
  }
}

static int connectTo(const char *host, const char *port, int timeoutSec) {
  struct addrinfo hints = {}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return -1;
  int s = socket(AF_INET, SOCK_STREAM, 0);
  setTimeouts(s, timeoutSec);
  if (connect(s, res->ai_addr, res->ai_addrlen) != 0) {
    close(s);
    s = -1;
  }
  freeaddrinfo(res);
  return s;
}

static bool login() {
  if (cs >= 0) return true;
  if (esp_timer_get_time() < noFtpUntil) return false;
  char host[64];
  pico_address(host, sizeof host);
  cs = connectTo(host, "21", 5);
  if (cs >= 0 && reply() == 220 && command("USER screen") / 100 == 3 && command("PASS screen") == 230 &&
      command("TYPE I") == 200) {
    setTimeouts(cs, 15);
    ESP_LOGI(TAG, "FTP to the Pico at %s", host);
    return true;
  }
  ESP_LOGW(TAG, "no FTP to the Pico at %s: Bluetooth/telnet for a minute", host);
  ftpClose();
  noFtpUntil = esp_timer_get_time() + 60 * 1000000LL;
  return false;
}

// Opens the passive data connection (before REST/RETR, as ftplib does).
static int passive() {
  if (command("PASV") != 227) return -1;
  const char *p = strchr(line, '(');
  unsigned a, b, c, d, hi, lo;
  if (!p || sscanf(p + 1, "%u,%u,%u,%u,%u,%u", &a, &b, &c, &d, &hi, &lo) != 6) return -1;
  char host[16], port[8];
  snprintf(host, sizeof host, "%u.%u.%u.%u", a, b, c, d);
  snprintf(port, sizeof port, "%u", hi * 256 + lo);
  return connectTo(host, port, 15);
}

static FtpResult once(const std::string &path, size_t start, bool sizeOnly,
                      const std::function<bool(const void *, size_t)> &sink, size_t *total) {
  int code = command("SIZE %s", path.c_str());
  if (code == 550) return FTP_NOFILE;
  if (code != 213) return FTP_FAIL;
  size_t size = strtoul(line + 4, nullptr, 10);
  if (total) *total = size;
  if (sizeOnly || start >= size) return FTP_OK;
  int ds = passive();
  if (ds < 0) return FTP_FAIL;
  char at[24];
  snprintf(at, sizeof at, "%u", (unsigned)start);
  if ((start && command("REST %s", at) != 350) || (code = command("RETR %s", path.c_str()), code != 150 && code != 125)) {
    close(ds);
    return code == 550 ? FTP_NOFILE : FTP_FAIL;
  }
  static char buf[4096];
  size_t got = 0;
  bool ok = true;
  for (int r; (r = recv(ds, buf, sizeof buf, 0)) > 0;) {
    got += r;
    if (!sink(buf, r)) {
      ok = false;
      break;
    }
  }
  close(ds);
  if (reply() / 100 != 2) return FTP_FAIL;  // 226 after a whole file
  return ok && got == size - start ? FTP_OK : FTP_FAIL;
}

FtpResult ftpRead(const std::string &, const std::string &path, size_t start, bool sizeOnly,
                  const std::function<bool(const void *, size_t)> &sink, size_t *total) {
  for (int attempt = 0; attempt < 2; attempt++) {  // a second try on a fresh connection (the Pico drops idle ones)
    if (!login()) return FTP_FAIL;
    size_t given = 0;  // a retry only if nothing reached the sink (it would get the start twice)
    FtpResult r = once(path, start, sizeOnly, [&](const void *d, size_t k) { given += k; return sink(d, k); }, total);
    if (r != FTP_FAIL) return r;
    ftpClose();
    if (given) return FTP_FAIL;
    if (attempt == 0) ESP_LOGW(TAG, "%s: FTP failed, again on a new connection", path.c_str());
  }
  return FTP_FAIL;
}

// The names in a folder, as LIST gives them.
static FtpResult listOnce(const std::string &path, std::string &out) {
  int ds = passive();
  if (ds < 0) return FTP_FAIL;
  int code = command("LIST %s", path.c_str());
  if (code != 150 && code != 125) {
    close(ds);
    return code == 550 ? FTP_NOFILE : FTP_FAIL;
  }
  char buf[1024];
  int r;
  while ((r = recv(ds, buf, sizeof buf, 0)) > 0) out.append(buf, r);
  close(ds);
  return reply() / 100 == 2 && r == 0 ? FTP_OK : FTP_FAIL;
}

FtpResult ftpList(const std::string &, const std::string &path, std::string &out) {
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!login()) return FTP_FAIL;
    out.clear();
    FtpResult r = listOnce(path, out);
    if (r != FTP_FAIL) return r;
    ftpClose();
  }
  return FTP_FAIL;
}
