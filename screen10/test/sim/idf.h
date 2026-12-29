// ESP-IDF as far as the 10" screen's sources need it, for running them on a PC (sim.cpp). Time is pretended: waiting only
// moves the clock. Tasks run when started, or by simTask() if they never end.
#pragma once
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <direct.h>
#include <io.h>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <vector>
typedef int esp_err_t;
// the card's limit of open files (sd.c's max_files)
extern int simOpen, simOpenMost;
inline FILE *simFopen(const char *p, const char *m) {
  FILE *f = simOpen < 12 ? fopen(p, m) : nullptr;
  if (f && ++simOpen > simOpenMost) simOpenMost = simOpen;
  return f;
}
inline int simFclose(FILE *f) { simOpen--; return fclose(f); }
// a power cut at the n-th renaming from now (0: none)
#include <filesystem>
struct SimCut {};
extern int simCutAt;
inline int simRename(const char *a, const char *b) {
  if (simCutAt && --simCutAt == 0) throw SimCut();
  return rename(a, b);
}
#define rename simRename
#define fopen simFopen
#define fclose simFclose
enum { ESP_OK = 0, ESP_FAIL = -1 };
extern uint32_t simNow;
inline int64_t esp_timer_get_time() { return (int64_t)simNow * 1000; }
enum { MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_INTERNAL = 2 };
inline void *heap_caps_malloc(size_t n, int) { return malloc(n); }
inline void *heap_caps_realloc(void *p, size_t n, int) { return realloc(p, n); }
inline size_t heap_caps_get_free_size(int) { return 100000; }
inline size_t heap_caps_get_largest_free_block(int) { return 50000; }
uint32_t esp_random();
uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t *d, uint32_t n);
extern int simRestarts;
inline void esp_restart() { simRestarts++; }
#define ESP_LOGI(...) (void)TAG_OK
#define ESP_LOGW(...) (void)TAG_OK
#define ESP_LOGE(...) (void)TAG_OK
constexpr int TAG_OK = 0;
inline int mkdir(const char *p, int) { return _mkdir(p); }
size_t strlcpy(char *d, const char *s, size_t n);
int mbedtls_base64_encode(unsigned char *d, size_t dn, size_t *on, const unsigned char *s, size_t n);
int mbedtls_base64_decode(unsigned char *d, size_t dn, size_t *on, const unsigned char *s, size_t n);

// ---- board.h's types
typedef void *esp_lcd_panel_io_handle_t, *esp_lcd_panel_handle_t, *esp_lcd_touch_handle_t, *i2c_master_bus_handle_t;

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
int xTaskCreate(TaskFunction_t fn, const char *name, int, void *, int, TaskHandle_t *);
inline int xTaskCreatePinnedToCore(TaskFunction_t fn, const char *n, int s, void *a, int p, TaskHandle_t *h, int) { return xTaskCreate(fn, n, s, a, p, h); }
inline void vTaskDelete(void *) {}
inline void vTaskDelay(uint32_t ms) { simNow += ms; }
TaskHandle_t xTaskGetCurrentTaskHandle();

// ---- the network: pico.c's telnet never finds anybody
struct in_addr_ { uint32_t s; };
struct sockaddr { int x; };
struct sockaddr_in { in_addr_ sin_addr; };
struct addrinfo { int ai_flags, ai_family, ai_socktype, ai_protocol; size_t ai_addrlen; sockaddr *ai_addr; };
enum { AF_INET, SOCK_STREAM, SOL_SOCKET, SO_RCVTIMEO, SO_SNDTIMEO, IPPROTO_TCP, TCP_NODELAY };
inline int getaddrinfo(const char *, const char *, const addrinfo *, addrinfo **) { return -1; }
inline void freeaddrinfo(addrinfo *) {}
inline int socket(int, int, int) { return -1; }
inline int setsockopt(int, int, int, const void *, size_t) { return -1; }
inline int connect(int, sockaddr *, size_t) { return -1; }
inline int send(int, const void *, size_t, int) { return -1; }
inline int recv(int, void *, size_t, int) { return -1; }
inline void inet_ntoa_r(in_addr_, char *b, size_t) { *b = 0; }

// ---- the JPEG engine: a stand-in picture of the file's own size
typedef int jpeg_decoder_handle_t;
struct jpeg_decode_engine_cfg_t { int intr_priority, timeout_ms; struct {} flags; };
struct jpeg_decode_picture_info_t { uint32_t width, height; int sample_method; };
enum jpeg_dir { JPEG_DEC_ALLOC_INPUT_BUFFER, JPEG_DEC_ALLOC_OUTPUT_BUFFER };
struct jpeg_decode_memory_alloc_cfg_t { jpeg_dir buffer_direction; };
enum { JPEG_DECODE_OUT_FORMAT_RGB565, JPEG_DEC_RGB_ELEMENT_ORDER_BGR, JPEG_DEC_RGB_ELEMENT_ORDER_RGB, JPEG_YUV_RGB_CONV_STD_BT601, JPEG_YUV_RGB_CONV_STD_BT709,
       JPEG_DOWN_SAMPLING_YUV444, JPEG_DOWN_SAMPLING_YUV422, JPEG_DOWN_SAMPLING_YUV420, JPEG_DOWN_SAMPLING_GRAY };
struct jpeg_decode_cfg_t { int output_format, rgb_order, conv_std; };
inline int jpeg_new_decoder_engine(const jpeg_decode_engine_cfg_t *, jpeg_decoder_handle_t *d) { *d = 1; return ESP_OK; }
int jpeg_decoder_get_info(const uint8_t *d, uint32_t n, jpeg_decode_picture_info_t *out);
inline void *jpeg_alloc_decoder_mem(size_t n, const jpeg_decode_memory_alloc_cfg_t *, size_t *got) { *got = n; return malloc(n); }
int jpeg_decoder_process(jpeg_decoder_handle_t, const jpeg_decode_cfg_t *, const uint8_t *, uint32_t, uint8_t *out, uint32_t size, uint32_t *got);
