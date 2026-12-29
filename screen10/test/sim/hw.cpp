// What idf.h promises, and the screen's own hardware files (Bluetooth, WiFi, FTP) replaced by the pretended board.
#include <Arduino.h>
#include <filesystem>
#include <fstream>
#include <map>
#include "../../../screen/test/sim/sim.h"
#include "../../../screen/src/ftpget.h"
#include "../../main/ble.h"
#include "../../main/net.h"
#include "../../main/newsystem.hpp"
namespace fs = std::filesystem;

uint32_t simNow = 1000;
std::vector<std::string> simProblems;
bool simVerbose = false, simFtp = true;
void problem(const std::string &s) { if (std::find(simProblems.begin(), simProblems.end(), s) != simProblems.end()) return; simProblems.push_back(s); printf("PROBLEM: %s\n", s.c_str()); }
uint32_t esp_random() { static uint32_t x = 1; return x = x * 1103515245 + 12345; }
size_t strlcpy(char *d, const char *s, size_t n) { snprintf(d, n, "%s", s); return strlen(s); }
uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t *d, uint32_t n) {
  crc = ~crc;
  while (n--) { crc ^= *d++; for (int k = 0; k < 8; k++) crc = crc & 1 ? crc >> 1 ^ 0xEDB88320u : crc >> 1; }
  return ~crc;
}
static const char *B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
int mbedtls_base64_encode(unsigned char *d, size_t, size_t *on, const unsigned char *s, size_t n) {
  size_t o = 0;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = s[i] << 16 | (i + 1 < n ? s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
    d[o++] = B64[v >> 18]; d[o++] = B64[v >> 12 & 63]; d[o++] = i + 1 < n ? B64[v >> 6 & 63] : '='; d[o++] = i + 2 < n ? B64[v & 63] : '=';
  }
  *on = o;
  return 0;
}
int mbedtls_base64_decode(unsigned char *d, size_t, size_t *on, const unsigned char *s, size_t n) {
  size_t o = 0; uint32_t v = 0; int bits = 0;
  for (size_t i = 0; i < n && s[i] != '='; i++) { v = v << 6 | (uint32_t)(strchr(B64, s[i]) - B64); bits += 6; if (bits >= 8) { bits -= 8; d[o++] = v >> bits; } }
  *on = o;
  return 0;
}
int jpeg_decoder_get_info(const uint8_t *d, uint32_t n, jpeg_decode_picture_info_t *out) {
  for (uint32_t i = 2; i + 9 < n && d[i] == 0xff;) {
    if (d[i + 1] == 0xc0) { out->height = d[i + 5] << 8 | d[i + 6]; out->width = d[i + 7] << 8 | d[i + 8]; out->sample_method = 0; return ESP_OK; }
    i += 2 + (d[i + 2] << 8 | d[i + 3]);
  }
  return ESP_FAIL;
}
int jpeg_decoder_process(jpeg_decoder_handle_t, const jpeg_decode_cfg_t *, const uint8_t *, uint32_t, uint8_t *out, uint32_t size, uint32_t *got) {
  memset(out, 0x42, size); *got = size; return ESP_OK;
}

// ---- tasks: one that ends runs at once; the others only by simTask, until their queue is empty
struct Stop {};
static std::map<std::string, TaskFunction_t> forever;
static std::string running = "main";
static int spare = 0;
SemaphoreHandle_t xSemaphoreCreateMutex() { return new Sem; }
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex() { auto s = new Sem; s->recursive = true; return s; }
int xSemaphoreTake(SemaphoreHandle_t s, uint32_t) { if (s->held && !s->recursive) { problem("a lock taken twice in task " + running); abort(); } s->held++; return pdTRUE; }
void xSemaphoreGive(SemaphoreHandle_t s) { s->held--; }
QueueHandle_t xQueueCreate(size_t n, size_t size) { return new Queue{size, n, {}}; }
int xQueueSend(QueueHandle_t q, const void *d, uint32_t) {
  if (q->q.size() >= q->cap) return 0;
  q->q.emplace_back((const char *)d, (const char *)d + q->size);
  return pdTRUE;
}
int xQueueReceive(QueueHandle_t q, void *d, uint32_t wait) {
  if (q->q.empty()) { if (wait == portMAX_DELAY || spare-- <= 0) throw Stop(); simNow += wait; return 0; }
  memcpy(d, q->q.front().data(), q->size);
  q->q.pop_front();
  return pdTRUE;
}
int xTaskCreate(TaskFunction_t fn, const char *name, int, void *, int, TaskHandle_t *) {
  for (const char *e : {"libsync", "icons", "favs", "akeys"}) if (!strcmp(e, name)) { forever[name] = fn; return pdPASS; }
  std::string was = running;
  running = name;
  fn(nullptr);
  running = was;
  return pdPASS;
}
void simTask(const char *name, int rounds) {
  if (!forever.count(name)) return;
  std::string was = running;
  running = name;
  spare = rounds;
  try { forever[name](nullptr); } catch (Stop &) {}
  running = was;
}
TaskHandle_t xTaskGetCurrentTaskHandle() { static std::map<std::string, char> ids; return &ids[running]; }

// ---- WiFi and Bluetooth: the pretended board answers
bool net_up() { return true; }
void net_start() {}
void net_get_status(net_status_t *s) { *s = {}; s->state = NET_CONNECTED; strcpy(s->ssid, "home"); }
void net_follow(const char *) {}
net_link_t net_link_pref() { return NET_LINK_AUTO; }
int simRestarts = 0;
int simOpen, simOpenMost, simCutAt;
net_setup_t simSaved;
bool net_has_config() { return true; }
bool net_knows(const char *s) { return !strcmp(s, "home"); }
const char *net_former_name() { return "Amiga-9"; }
bool net_save_setup(const net_setup_t *s, char *, size_t) { simSaved = *s; newSystemMoved("2C:CF:67:00:00:09", s->ble); newSystemCancel(); return true; }
void net_note_identity(const char *, const char *, const char *) {}
std::string netSystemName() { return "Multicore-1"; }
std::string netSystemHost() { return "multicore-1"; }
std::string netSystemBle() { return ""; }
static bool linked = false;
static std::string arrived;
bool ble_start() { return true; }
bool ble_ready() { return true; }
bool ble_connect(const char *, char *err, size_t n) { if (!simBoard.up()) { snprintf(err, n, "no Pico"); return false; } linked = true; arrived = "\r\n> "; return true; }
bool ble_connected() { linked = linked && simBoard.up(); return linked; }
void ble_disconnect() { linked = false; }
bool ble_write(const char *d, size_t n) { arrived += simBoard.answer(std::string(d, n)); return true; }
size_t ble_take(char *buf, size_t len, size_t cap) {
  size_t n = std::min(arrived.size(), cap - 1 - len);
  memcpy(buf + len, arrived.data(), n);
  arrived.erase(0, n);
  return len + n;
}
int ble_scan_picos(ble_pico_ad_t *o, int, int) {
  o[0] = {"88:00:00:00:00:09", "Amiga-9", true, -40};
  o[1] = {"2C:CF:67:00:00:01", "Multicore-1", true, -50};
  o[2] = {"2C:CF:67:00:00:02", "Amiga Tango Pico", false, -60};
  return 3;
}
void ble_set_target(const char *) {}
const char *ble_address() { return "2C:CF:67:00:00:01"; }
ble_timing_t ble_last_timing() { return {}; }

void ftpClose() {}
FtpResult ftpRead(const std::string &, const std::string &path, size_t start, bool sizeOnly, const std::function<bool(const void *, size_t)> &sink, size_t *total) {
  simBoard.cardUsed(false, "FTP " + path);
  if (!simFtp) return FTP_FAIL;
  std::ifstream f(simBoard.card + path, std::ios::binary);
  if (!f) return FTP_NOFILE;
  std::string s((std::istreambuf_iterator<char>(f)), {});
  if (total) *total = s.size();
  if (!sizeOnly && start < s.size()) sink(s.data() + start, s.size() - start);
  return FTP_OK;
}
FtpResult ftpList(const std::string &, const std::string &path, std::string &out) {
  simBoard.cardUsed(false, "FTP " + path);
  out.clear();
  if (!simFtp) return FTP_FAIL;
  if (!fs::is_directory(simBoard.card + path)) return FTP_NOFILE;
  for (auto &e : fs::directory_iterator(simBoard.card + path))
    out += std::string(e.is_directory() ? "d" : "-") + "rw-r--r--   1 fpga fpga       1234 Dec 24  2026 " + e.path().filename().string() + "\r\n";
  return FTP_OK;
}
extern "C" void lvgl_port_take_stats(uint32_t *a, uint32_t *b, uint32_t *c) { *a = *b = *c = 0; }
asm(".section .rdata\n.globl _binary_amiga_565_start\n_binary_amiga_565_start: .incbin \"logos/amiga.565\"\n"
    ".globl _binary_acorn_565_start\n_binary_acorn_565_start: .incbin \"logos/acorn.565\"\n"
    ".globl _binary_c64_565_start\n_binary_c64_565_start: .incbin \"logos/c64.565\"\n.text\n");
