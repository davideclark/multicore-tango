// The ESP32 and its libraries as far as the screen's sources need them, for running them on a PC (sim.cpp). Time is
// pretended: delay() only moves the clock. Tasks run when started, or by simTask() if they never end.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <strings.h>
#include <vector>

#define PROGMEM
#define PGM_P const char *
#define PSTR(s) (s)
#define pgm_read_byte(p) (*(const uint8_t *)(p))
#define pgm_read_byte_near pgm_read_byte
#define memcpy_P memcpy
#define strlen_P strlen
#define strcpy_P strcpy
#define memmove_P memmove
#define F(s) (s)
#define RTC_NOINIT_ATTR
#define ESP_ARDUINO_VERSION_MAJOR 2
class __FlashStringHelper;
typedef bool boolean;
typedef uint8_t byte;
#include "WString.h"
using std::max;
using std::min;
inline bool isDigit(int c) { return c >= 48 && c <= 57; }
#include "stdlib_noniso.h"
#define log_e(...)
#define log_w(...)
#define constrain(x, a, b) ((x) < (a) ? (a) : (x) > (b) ? (b) : (x))
#undef PI
#define PI 3.14159265f
uint32_t millis();
uint32_t micros();
void delay(uint32_t ms);
uint32_t esp_random();
void configTime(long, int, const char *);
#define ps_malloc malloc
#define ps_realloc realloc
size_t strlcpy(char *d, const char *s, size_t n);
struct SerialT {
    void begin(int) {}
    int available() { return 0; }
    int read() { return -1; }
    size_t write(const uint8_t *, size_t n) { return n; }
    void println(const char *s) { printf("%s\n", s); }
    int printf(const char *f, ...);
};
extern SerialT Serial;
struct EspT { uint32_t getFreePsram() { return 8000000; } void restart() { abort(); } };
extern EspT ESP;
enum { MALLOC_CAP_INTERNAL };
inline size_t heap_caps_get_free_size(int) { return 100000; }
inline size_t heap_caps_get_largest_free_block(int) { return 50000; }
typedef int (*vprintf_like_t)(const char *, va_list);
inline void esp_log_set_vprintf(vprintf_like_t) {}
enum esp_reset_reason_t { ESP_RST_POWERON, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_BROWNOUT };
inline esp_reset_reason_t esp_reset_reason() { return ESP_RST_POWERON; }
uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t *d, uint32_t n);
int mbedtls_base64_encode(unsigned char *d, size_t dn, size_t *on, const unsigned char *s, size_t n);
int mbedtls_base64_decode(unsigned char *d, size_t dn, size_t *on, const unsigned char *s, size_t n);

// ---- FreeRTOS
typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
typedef int BaseType_t;
struct Sem { int held = 0; bool recursive = false; };
typedef Sem *SemaphoreHandle_t;
struct Queue { size_t size, cap; std::deque<std::vector<char>> q; };
typedef Queue *QueueHandle_t;
constexpr int pdTRUE = 1, pdPASS = 1, pdFALSE = 0, tskIDLE_PRIORITY = 0;
constexpr uint32_t portMAX_DELAY = 0xffffffff;
#define pdMS_TO_TICKS(x) (x)
SemaphoreHandle_t xSemaphoreCreateMutex();
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex();
int xSemaphoreTake(SemaphoreHandle_t s, uint32_t wait);
void xSemaphoreGive(SemaphoreHandle_t s);
inline int xSemaphoreTakeRecursive(SemaphoreHandle_t s, uint32_t w) { return xSemaphoreTake(s, w); }
inline void xSemaphoreGiveRecursive(SemaphoreHandle_t s) { xSemaphoreGive(s); }
QueueHandle_t xQueueCreate(size_t n, size_t size);
int xQueueSend(QueueHandle_t q, const void *d, uint32_t wait);
int xQueueReceive(QueueHandle_t q, void *d, uint32_t wait);
inline int uxQueueMessagesWaiting(QueueHandle_t q) { return q->q.size(); }
int xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, int, void *, int, TaskHandle_t *, int);
inline void vTaskDelete(void *) {}
void vTaskDelay(int);
TaskHandle_t xTaskGetCurrentTaskHandle();

// ---- the card, a folder of the PC
constexpr const char *FILE_READ = "r", *FILE_WRITE = "w", *FILE_APPEND = "a";
struct File {
    std::shared_ptr<std::FILE> f;
    explicit operator bool() const { return !!f; }
    size_t size();
    size_t read(uint8_t *d, size_t n) { return fread(d, 1, n, f.get()); }
    size_t write(const uint8_t *d, size_t n) { return fwrite(d, 1, n, f.get()); }
    bool seek(size_t at) { return !fseek(f.get(), (long)at, SEEK_SET) && at <= size(); }
    int available() { return (int)(size() - ftell(f.get())); }
    String readStringUntil(char e) { String s; for (int c; (c = fgetc(f.get())) != EOF && c != e;) s += (char)c; return s; }
    size_t print(const String &s) { return write((const uint8_t *)s.c_str(), s.length()); }
    void println(const String &s) { print(s + "\r\n"); }
    void close() { f.reset(); }
};
struct SdT {
    File open(const String &p, const char *mode = "r");
    bool exists(const String &p);
    bool remove(const String &p);
    bool rename(const String &a, const String &b);
    bool mkdir(const String &p);
};
extern SdT SD;

// ---- WiFi: only telnet's client, never connected
enum { WL_CONNECTED = 3 };
struct WiFiT { int status() { return WL_CONNECTED; } };
extern WiFiT WiFi;
struct WiFiClient {
    bool connected() { return false; }
    int available() { return 0; }
    int read() { return -1; }
    void stop() {}
    bool connect(const char *, uint16_t, int) { return false; }
    void setNoDelay(bool) {}
    size_t print(const String &s) { return s.length(); }
};

// ---- the display
constexpr uint16_t BLACK = 0, WHITE = 0xffff;
struct Arduino_Canvas {
    static constexpr int W = 480, H = 320;
    uint16_t px[W * H];
    int size = 1, cx = 0, cy = 0;
    uint16_t col = WHITE;
    void dot(int x, int y, uint16_t c) { if (x >= 0 && y >= 0 && x < W && y < H) px[y * W + x] = c; }
    uint16_t color565(int r, int g, int b) { return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3; }
    void fillScreen(uint16_t c) { fillRect(0, 0, W, H, c); }
    void fillRect(int x, int y, int w, int h, uint16_t c) { for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) dot(x + i, y + j, c); }
    void drawRect(int x, int y, int w, int h, uint16_t c) { drawRoundRect(x, y, w, h, 0, c); }
    void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c);
    void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c);
    void drawLine(int x0, int y0, int x1, int y1, uint16_t c);
    void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c);
    void draw16bitRGBBitmap(int x, int y, uint16_t *b, int w, int h) { for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) dot(x + i, y + j, b[j * w + i]); }
    void setTextSize(int s) { size = s; }
    void setTextColor(uint16_t c) { col = c; }
    void setCursor(int x, int y) { cx = x; cy = y; }
    void print(const String &s);
    void flush() {}
};

// ---- JPEGs: a grey stand-in of the Acorn pictures' size
enum { JDR_OK };
struct TJpgT {
    bool (*cb)(int16_t, int16_t, uint16_t, uint16_t, uint16_t *) = nullptr;
    int getJpgSize(uint16_t *w, uint16_t *h, const uint8_t *, uint32_t) { *w = 240; *h = 150; return JDR_OK; }
    void setJpgScale(int) {}
    void setSwapBytes(bool) {}
    void setCallback(bool (*c)(int16_t, int16_t, uint16_t, uint16_t, uint16_t *)) { cb = c; }
    void drawJpg(int, int, const uint8_t *, uint32_t) { static uint16_t row[240]; for (auto &x : row) x = 0x4208; for (int y = 0; y < 150; y++) cb(0, y, 240, 1, row); }
};
extern TJpgT TJpgDec;
