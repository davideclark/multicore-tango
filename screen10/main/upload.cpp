#include "upload.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>
#include <string>

#include "esp_crc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net.h"
#include "sdcard.h"
#include "ui.hpp"

#if __has_include("../../screen/src/upload_key.h")
#include "../../screen/src/upload_key.h"
#endif

static const char *TAG = "upload";

#ifdef UPLOAD_KEY
namespace {
constexpr size_t CHUNK = 16384;

esp_err_t reply(httpd_req_t *r, const char *status, const char *msg) {
  httpd_resp_set_status(r, status);
  httpd_resp_set_type(r, "text/plain");
  return httpd_resp_sendstr(r, msg);
}

bool keyOk(httpd_req_t *r) {
  char k[96];
  return httpd_req_get_hdr_value_str(r, "X-Key", k, sizeof k) == ESP_OK && strcmp(k, UPLOAD_KEY) == 0;
}

// %XX in a query value (the server quotes paths; '/' stays as it is)
void urlDecode(char *s) {
  char *o = s;
  for (; *s; s++) {
    if (*s == '%' && s[1] && s[2]) {
      char h[3] = {s[1], s[2], 0};
      *o++ = (char)strtol(h, nullptr, 16);
      s += 2;
    } else *o++ = *s == '+' ? ' ' : *s;
  }
  *o = 0;
}

// Only what tools/build_esp32_card.py writes: letters, digits, . _ - and /, no "..", nothing of this screen's own.
bool pathOk(const char *p) {
  size_t n = strlen(p);
  if (n == 0 || n > 100 || p[0] == '/' || strstr(p, "..") || strstr(p, "//")) return false;
  for (const char *c = p; *c; c++)
    if (!(isalnum((unsigned char)*c) || strchr("._-/", *c))) return false;
  return strcmp(p, "wifi.json") != 0 && strcmp(p, "overrides.json") != 0;
}

void makeDirs(const std::string &full) {
  for (size_t at = strlen(SD_ROOT "/launcher/"); (at = full.find('/', at)) != std::string::npos; at++)
    mkdir(full.substr(0, at).c_str(), 0775);  // EEXIST is fine
}

esp_err_t fileHandler(httpd_req_t *r) {
  if (!keyOk(r)) return reply(r, "403 Forbidden", "wrong key\n");
  char q[256], path[128], off[24];
  if (httpd_req_get_url_query_str(r, q, sizeof q) != ESP_OK || httpd_query_key_value(q, "path", path, sizeof path) != ESP_OK)
    return reply(r, "400 Bad Request", "no path\n");
  urlDecode(path);
  if (!pathOk(path)) return reply(r, "400 Bad Request", "path not allowed\n");
  bool at = httpd_query_key_value(q, "offset", off, sizeof off) == ESP_OK;
  long offset = at ? strtol(off, nullptr, 10) : 0;
  std::string full = std::string(SD_ROOT "/launcher/") + path, tmp = full + ".up";
  makeDirs(full);
  FILE *f = at ? fopen(full.c_str(), "r+b") : fopen(tmp.c_str(), "wb");
  if (at && !f) f = fopen(full.c_str(), "w+b");
  if (!f) return reply(r, "500 Internal Server Error", "cannot open the file\n");
  char *buf = (char *)malloc(CHUNK);
  bool ok = buf != nullptr;
  if (ok && at) {  // grow the file with zeros (blank icons) up to the offset, then write there
    fseek(f, 0, SEEK_END);
    long have = ftell(f);
    memset(buf, 0, CHUNK);
    while (ok && have < offset) {
      size_t n = (size_t)std::min<long>((long)CHUNK, offset - have);
      ok = fwrite(buf, 1, n, f) == n;
      have += n;
    }
    ok = ok && fseek(f, offset, SEEK_SET) == 0;
  }
  size_t left = r->content_len, total = 0;
  while (ok && left > 0) {
    int n = httpd_req_recv(r, buf, std::min(left, CHUNK));
    if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
    if (n <= 0) ok = false;
    else {
      ok = fwrite(buf, 1, n, f) == (size_t)n;
      left -= n;
      total += n;
    }
  }
  free(buf);
  ok = fclose(f) == 0 && ok;
  if (ok && !at) {  // the new file replaces the old one only once it is complete
    remove(full.c_str());
    ok = rename(tmp.c_str(), full.c_str()) == 0;
  }
  if (!ok) {
    if (!at) remove(tmp.c_str());
    ESP_LOGW(TAG, "%s: failed after %u bytes", path, (unsigned)total);
    return reply(r, "500 Internal Server Error", "write failed\n");
  }
  ESP_LOGI(TAG, "%s: %u bytes%s", path, (unsigned)total, at ? " (in place)" : "");
  char msg[32];
  snprintf(msg, sizeof msg, "OK %u\n", (unsigned)total);
  return reply(r, "200 OK", msg);
}

esp_err_t reloadHandler(httpd_req_t *r) {
  if (!keyOk(r)) return reply(r, "403 Forbidden", "wrong key\n");
  char q[96], sec[32];
  if (httpd_req_get_url_query_str(r, q, sizeof q) != ESP_OK || httpd_query_key_value(q, "section", sec, sizeof sec) != ESP_OK)
    return reply(r, "400 Bad Request", "no section\n");
  if (!uiReloadSection(sec)) return reply(r, "404 Not Found", "no such section\n");
  ESP_LOGI(TAG, "reload %s", sec);
  return reply(r, "200 OK", "OK\n");
}

// The size and CRC-32 (zlib's) of a file, so the web launcher can check what it sent: "<size> <crc32 hex>"
esp_err_t sumHandler(httpd_req_t *r) {
  if (!keyOk(r)) return reply(r, "403 Forbidden", "wrong key\n");
  char q[256], path[128];
  if (httpd_req_get_url_query_str(r, q, sizeof q) != ESP_OK || httpd_query_key_value(q, "path", path, sizeof path) != ESP_OK)
    return reply(r, "400 Bad Request", "no path\n");
  urlDecode(path);
  if (!pathOk(path) && strcmp(path, "overrides.json") != 0) return reply(r, "400 Bad Request", "path not allowed\n");
  FILE *f = fopen((std::string(SD_ROOT "/launcher/") + path).c_str(), "rb");
  if (!f) return reply(r, "404 Not Found", "no such file\n");
  char *buf = (char *)malloc(CHUNK);
  uint32_t crc = 0;
  size_t size = 0, n;
  while (buf && (n = fread(buf, 1, CHUNK, f)) > 0) {
    crc = esp_crc32_le(crc, (const uint8_t *)buf, n);
    size += n;
  }
  free(buf);
  fclose(f);
  char msg[40];
  snprintf(msg, sizeof msg, "%u %08lx\n", (unsigned)size, (unsigned long)crc);
  return reply(r, "200 OK", msg);
}

// a file of the launcher's, read back (checking what the screen made of the title list: libsync.cpp)
esp_err_t getHandler(httpd_req_t *r) {
  if (!keyOk(r)) return reply(r, "403 Forbidden", "wrong key\n");
  char q[256], path[128];
  if (httpd_req_get_url_query_str(r, q, sizeof q) != ESP_OK || httpd_query_key_value(q, "path", path, sizeof path) != ESP_OK)
    return reply(r, "400 Bad Request", "no path\n");
  urlDecode(path);
  if (!pathOk(path) && strcmp(path, "overrides.json") != 0) return reply(r, "400 Bad Request", "path not allowed\n");
  FILE *f = fopen((std::string(SD_ROOT "/launcher/") + path).c_str(), "rb");
  if (!f) return reply(r, "404 Not Found", "no such file\n");
  char *buf = (char *)malloc(CHUNK);
  size_t n;
  httpd_resp_set_type(r, "application/octet-stream");
  while (buf && (n = fread(buf, 1, CHUNK, f)) > 0) httpd_resp_send_chunk(r, buf, n);
  free(buf);
  fclose(f);
  return httpd_resp_send_chunk(r, nullptr, 0);
}

esp_err_t infoHandler(httpd_req_t *r) {
  httpd_resp_set_type(r, "application/json");
  std::string host = netSystemHost();
  std::string name = (host.empty() ? std::string("amiga") : host) + "-screen-10";
  std::string j = "{\"screen\":\"10in\",\"name\":\"" + name + "\",\"system\":\"" + netSystemName() + "\",\"uploads\":true}";
  return httpd_resp_sendstr(r, j.c_str());
}

// Testing first-run setup without taking the card out (as the S3 screens' serial f / F): POST /firstrun?op=aside renames
// wifi.json to wifi.keep and restarts (the setup pages come up); op=restore puts it back (what setup wrote is kept as
// wifi.setup) and restarts. Needs the key, as uploads do.
esp_err_t firstrunHandler(httpd_req_t *r) {
  if (!keyOk(r)) return reply(r, "403 Forbidden", "wrong key\n");
  char q[64] = "", op[16] = "";
  httpd_req_get_url_query_str(r, q, sizeof q);
  httpd_query_key_value(q, "op", op, sizeof op);
  const char *j = SD_ROOT "/launcher/wifi.json", *keep = SD_ROOT "/launcher/wifi.keep", *made = SD_ROOT "/launcher/wifi.setup";
  struct stat st;
  bool ok = false;
  if (!strcmp(op, "aside")) ok = stat(keep, &st) != 0 && stat(j, &st) == 0 && rename(j, keep) == 0;
  else if (!strcmp(op, "restore")) {
    ok = stat(keep, &st) == 0;
    if (ok && stat(j, &st) == 0) {
      remove(made);
      rename(j, made);
    }
    ok = ok && rename(keep, j) == 0;
  }
  if (!ok) return reply(r, "409 Conflict", "nothing done (aside needs wifi.json and no wifi.keep; restore needs wifi.keep)\n");
  ESP_LOGW(TAG, "first-run test: %s, restarting", op);
  reply(r, "200 OK", "OK, restarting\n");
  vTaskDelay(pdMS_TO_TICKS(300));
  esp_restart();
  return ESP_OK;
}
}  // namespace

void upload_start(void) {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.stack_size = 6144;
  c.lru_purge_enable = true;
  c.recv_wait_timeout = 15;
  httpd_handle_t h = nullptr;
  if (httpd_start(&h, &c) != ESP_OK) {
    ESP_LOGE(TAG, "cannot start the HTTP server");
    return;
  }
  httpd_uri_t file = {.uri = "/file", .method = HTTP_PUT, .handler = fileHandler, .user_ctx = nullptr};
  httpd_uri_t reload = {.uri = "/reload", .method = HTTP_POST, .handler = reloadHandler, .user_ctx = nullptr};
  httpd_uri_t info = {.uri = "/info", .method = HTTP_GET, .handler = infoHandler, .user_ctx = nullptr};
  httpd_uri_t sum = {.uri = "/sum", .method = HTTP_GET, .handler = sumHandler, .user_ctx = nullptr};
  httpd_uri_t firstrun = {.uri = "/firstrun", .method = HTTP_POST, .handler = firstrunHandler, .user_ctx = nullptr};
  httpd_register_uri_handler(h, &firstrun);
  httpd_register_uri_handler(h, &sum);
  httpd_register_uri_handler(h, &file);
  httpd_register_uri_handler(h, &reload);
  httpd_register_uri_handler(h, &info);
  httpd_uri_t get = {.uri = "/file", .method = HTTP_GET, .handler = getHandler, .user_ctx = nullptr};
  httpd_register_uri_handler(h, &get);
  ESP_LOGI(TAG, "listening on port %d", c.server_port);
}
#else
void upload_start(void) { ESP_LOGW(TAG, "built without esp32/src/upload_key.h: uploads are off"); }
#endif
