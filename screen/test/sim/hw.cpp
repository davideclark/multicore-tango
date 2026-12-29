// What Arduino.h promises, and the screen's own hardware files (board, touch, Bluetooth, WiFi, FTP, upload) replaced.
#include "sim.h"
#include "../../src/blelink.h"
#include "../../src/board.h"
#include "../../src/ftpget.h"
#include "../../src/touch.h"
#include "../../src/upload.h"
#include "../../src/wifinet.h"
#include <filesystem>
#include <glcdfont.h>
namespace fs = std::filesystem;

SerialT Serial; EspT ESP; SdT SD; WiFiT WiFi; TJpgT TJpgDec; BleLink bleLink;
void BleLink::begin() {}
uint32_t simNow = 1000;
std::string simCard;
std::vector<std::string> simProblems;
bool simVerbose = false, simFtp = true;
void problem(const std::string &s) { simProblems.push_back(s); printf("PROBLEM: %s\n", s.c_str()); }
uint32_t millis() { return simNow; }
uint32_t micros() { return simNow * 1000; }
void delay(uint32_t ms) { simNow += ms; }
void vTaskDelay(int ms) { simNow += ms; }
uint32_t esp_random() { static uint32_t x = 1; return x = x * 1103515245 + 12345; }
void configTime(long, int, const char *) {}
extern "C" char *dtostrf(double v, int w, unsigned p, char *s) { sprintf(s, "%*.*f", w, p, v); return s; }
extern "C" char *ultoa(unsigned long v, char *s, int base) { return _ultoa(v, s, base); }
extern "C" char *utoa(unsigned v, char *s, int base) { return _ultoa(v, s, base); }
size_t strlcpy(char *d, const char *s, size_t n) { snprintf(d, n, "%s", s); return strlen(s); }
int SerialT::printf(const char *f, ...) { if (!simVerbose) return 0; va_list a; va_start(a, f); int n = vprintf(f, a); va_end(a); return n; }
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

// ---- tasks: one that ends runs at once; the others only by simTask, until their queue is empty
struct Stop {};
static std::map<std::string, TaskFunction_t> forever;
static std::string running = "main";
static int spare = 0;
static const char *ENDLESS[] = {"libsync", "icons", "favs"};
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
int xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, int, void *, int, TaskHandle_t *, int) {
    for (const char *e : ENDLESS) if (!strcmp(e, name)) { forever[name] = fn; return pdPASS; }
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

// ---- the screen's card
static std::string at(const String &p) { return simCard + p.c_str(); }
size_t File::size() { long a = ftell(f.get()); fseek(f.get(), 0, SEEK_END); long n = ftell(f.get()); fseek(f.get(), a, SEEK_SET); return n; }
File SdT::open(const String &p, const char *mode) {
    File f;
    if (fs::is_directory(at(p))) return f;
    std::string m = mode;
    m.insert(1, "b");
    if (FILE *h = fopen(at(p).c_str(), m.c_str())) f.f = std::shared_ptr<FILE>(h, fclose);
    return f;
}
bool SdT::exists(const String &p) { return fs::exists(at(p)); }
bool SdT::remove(const String &p) { std::error_code e; return fs::remove(at(p), e); }
bool SdT::rename(const String &a, const String &b) { std::error_code e; fs::rename(at(a), at(b), e); return !e; }
bool SdT::mkdir(const String &p) { std::error_code e; return fs::create_directory(at(p), e); }

// ---- the display
void Arduino_Canvas::fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    for (int j = 0; j < h; j++) {
        int d = j < r ? r - j : j >= h - r ? j - (h - r - 1) : 0, in = d ? r - (int)sqrt((double)r * r - (d - .5) * (d - .5)) : 0;
        fillRect(x + in, y + j, w - 2 * in, 1, c);
    }
}
void Arduino_Canvas::drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    fillRect(x + r, y, w - 2 * r, 1, c); fillRect(x + r, y + h - 1, w - 2 * r, 1, c);
    fillRect(x, y + r, 1, h - 2 * r, c); fillRect(x + w - 1, y + r, 1, h - 2 * r, c);
    for (int a = 0; a <= 90 && r; a += 5) {
        int dx = r - (int)lround(r * cos(a * PI / 180)), dy = r - (int)lround(r * sin(a * PI / 180));
        dot(x + dx, y + dy, c); dot(x + w - 1 - dx, y + dy, c); dot(x + dx, y + h - 1 - dy, c); dot(x + w - 1 - dx, y + h - 1 - dy, c);
    }
}
void Arduino_Canvas::drawLine(int x0, int y0, int x1, int y1, uint16_t c) {
    int n = max(abs(x1 - x0), abs(y1 - y0));
    for (int i = 0; i <= n; i++) dot(x0 + (n ? (x1 - x0) * i / n : 0), y0 + (n ? (y1 - y0) * i / n : 0), c);
}
void Arduino_Canvas::fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    auto side = [](int ax, int ay, int bx, int by, int x, int y) { return (bx - ax) * (y - ay) - (by - ay) * (x - ax); };
    for (int y = min({y0, y1, y2}); y <= max({y0, y1, y2}); y++)
        for (int x = min({x0, x1, x2}); x <= max({x0, x1, x2}); x++) {
            int a = side(x0, y0, x1, y1, x, y), b = side(x1, y1, x2, y2, x, y), d = side(x2, y2, x0, y0, x, y);
            if ((a >= 0 && b >= 0 && d >= 0) || (a <= 0 && b <= 0 && d <= 0)) dot(x, y, c);
        }
}
void Arduino_Canvas::print(const String &s) {
    for (size_t k = 0; k < s.length(); k++) {
        unsigned char ch = s[k];
        if (ch >= 0x80) problem(std::string("a character the font doesn't have: ") + s.c_str());
        for (int i = 0; i < 5; i++) for (int j = 0; j < 8; j++) if (font[ch * 5 + i] >> j & 1) fillRect(cx + i * size, cy + j * size, size, size, col);
        // text that leaves the screen on the right is lost (above and below: scrolled)
        if (cx + 5 * size > W && cy >= 0 && cy < H && ch != ' ') { problem(std::string("text runs off the screen: ") + s.c_str()); return; }
        cx += 6 * size;
    }
}
static Arduino_Canvas canvas;
bool boardBegin() { return true; }
Arduino_Canvas *boardCanvas() { return &canvas; }
void boardCalibrate() {}
void uploadTick() {}

// ---- touch
static std::deque<TouchSample> touches;
static int bus = 0;
void touchStartTask() {}
bool touchNext(TouchSample &s) { if (touches.empty()) return false; s = touches.front(); touches.pop_front(); return true; }
void touchBusLock() { if (bus++) { problem("the card's lock taken twice"); abort(); } }
void touchBusUnlock() { bus--; }
void simTouch(int x, int y0, int y1) {
    for (int i = 0; i < 12; i++) touches.push_back({simNow += 8, (int16_t)x, (int16_t)(i < 4 ? y0 : y0 + (y1 - y0) * (i - 3) / 8), true});
}

// ---- WiFi and Bluetooth: the pretended board answers
bool wifiUp() { return true; }
void wifiBegin() {}
void wifiTick() {}
void wifiFollow(const String &) {}
void wifiDiagnose() {}
String wifiStatus() { return "Screen WiFi: home"; }
bool wifiHasConfig() { return true; }
String wifiSystemName() { return "Multicore-1"; }
String wifiSystemHost() { return "multicore-1"; }
String wifiSystemBle() { return ""; }
void wifiNoteIdentity(const String &, const String &, const String &) {}
bool wifiSaveSetup(const WifiSetup &, String &) { return true; }
static bool linked = false;
static std::string arrived;
bool BleLink::connect(const String &, String &err) { if (!simBoard.up()) { err = "no Pico"; return false; } linked = true; arrived = "\r\n> "; return true; }
bool BleLink::connected() { linked = linked && simBoard.up(); return linked; }
void BleLink::disconnect() { linked = false; }
bool BleLink::write(const String &s) { arrived += simBoard.answer(s.c_str()); return true; }
void BleLink::take(String &into) { into += arrived.c_str(); arrived.clear(); }
std::vector<PicoAd> BleLink::scanPicos(uint32_t) { return {}; }
void BleLink::setTarget(const String &) {}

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
asm(".section .rdata\n.globl _binary__pio_logos_amiga_565_start\n_binary__pio_logos_amiga_565_start: .incbin \"logos/amiga.565\"\n"
    ".globl _binary__pio_logos_acorn_565_start\n_binary__pio_logos_acorn_565_start: .incbin \"logos/acorn.565\"\n"
    ".globl _binary__pio_logos_c64_565_start\n_binary__pio_logos_c64_565_start: .incbin \"logos/c64.565\"\n.text\n");
