// The Pico's command shell over Bluetooth LE (ble.c) or telnet (port 23). Same protocol and rules as the S3 screens
// (esp32/src/pico.cpp): wait for the "> " prompt, send one line, the reply is everything up to the next prompt.
#include "pico.h"
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include "ble.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

static const char *TAG = "pico";
static SemaphoreHandle_t mu;
static char host[64] = PICO_HOST_DEFAULT;
static char learned[16];  // the address the Pico last reported (wifi status): beats `host`, which goes stale
static char ble_want[18];
static pico_link_t link_pref = PICO_LINK_AUTO;
static const char *used = "";
static int64_t ble_failed_at;  // esp_timer time of the last Bluetooth failure (0 = none)

#define RAW_MAX 8192
#define BLE_RETRY_AFTER_US (60 * 1000000LL)  // in auto mode, after a failed connect use telnet for a while
#define BLE_CONNECT_TRIES 3                  // connects that fail before anything is sent, then telnet

static int64_t now_us(void) { return esp_timer_get_time(); }

void pico_init(void) {
  if (!mu) mu = xSemaphoreCreateRecursiveMutex();
}

static void lock(void) {
  pico_init();
  xSemaphoreTakeRecursive(mu, portMAX_DELAY);
}
static void unlock(void) { xSemaphoreGiveRecursive(mu); }

void pico_set_host(const char *h) {
  lock();
  strlcpy(host, h, sizeof(host));
  unlock();
}

void pico_set_link(pico_link_t l, const char *ble_address) {
  lock();
  link_pref = l;
  strlcpy(ble_want, ble_address ? ble_address : "", sizeof(ble_want));
  unlock();
}

const char *pico_link_used(void) { return used; }

void pico_address(char *out, size_t n) {
  lock();
  strlcpy(out, learned[0] ? learned : host, n);
  unlock();
}

void pico_learn_address(const char *ip) {
  lock();
  if (strcmp(learned, ip ? ip : "") != 0) {
    strlcpy(learned, ip ? ip : "", sizeof(learned));
    ESP_LOGI(TAG, "the Pico reports its address as %s (telnet fall-back)", learned);
  }
  unlock();
}

// ---- the reply: shared by both links ----

// Drop telnet option negotiation (IAC verb option) and carriage returns into `out`.
static void strip_telnet(const char *in, size_t n, char *out) {
  size_t o = 0;
  for (size_t i = 0; i < n;) {
    uint8_t c = (uint8_t)in[i];
    if (c == 255) { i += 3; continue; }
    if (c != '\r') out[o++] = (char)c;
    i++;
  }
  out[o] = 0;
}

// The prompt is "> " at the start of a line. Length of the text before it, or -1 if not there yet. Several commands in
// one message (joined with "\r": keys for an Acorn) are answered with a prompt each: the last of them counts.
static int find_prompt(const char *t, int prompts) {
  const char *p = strncmp(t, "> ", 2) == 0 ? t : strstr(t, "\n> ");
  while (p && --prompts > 0) p = strstr(p + 1, "\n> ");
  return p ? (int)(p - t) : -1;
}
static int prompts_of(const char *line) {
  int n = 1;
  for (; *line; line++) n += *line == '\r';
  return n;
}

// `text` is the cleaned reply (before the prompt): drop our own echo and empty lines.
static void make_reply(const char *line, const char *text, char *reply, size_t reply_len) {
  size_t ll = strlen(line), o = 0;
  if (strncmp(text, line, ll) == 0) text += ll;
  for (const char *p = text; *p && o + 1 < reply_len; p++) {
    if (*p == '\n' && (o == 0 || reply[o - 1] == '\n')) continue;
    reply[o++] = *p;
  }
  while (o > 0 && reply[o - 1] == '\n') o--;
  reply[o] = 0;
}

typedef struct {
  char raw[RAW_MAX + 1];
  char clean[RAW_MAX + 1];
} bufs_t;

// ---- telnet ----

typedef enum { NOT_SENT, SENT } sent_t;

// Reads until the prompt. The Pico mirrors its debug log into the session and a command's log lines can arrive after
// its prompt, so the reply ends at the first prompt. On success b->clean holds the text before it.
static bool telnet_read(int s, bufs_t *b, uint32_t timeout_ms, char *err, size_t err_len, int prompts) {
  size_t n = 0;
  int64_t end = now_us() + (int64_t)timeout_ms * 1000;
  while (now_us() < end) {
    int64_t left_ms = (end - now_us()) / 1000;
    struct timeval tv = {.tv_sec = left_ms / 1000, .tv_usec = (left_ms % 1000) * 1000 + 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (n >= RAW_MAX) { snprintf(err, err_len, "reply too long"); return false; }
    int r = recv(s, b->raw + n, RAW_MAX - n, 0);
    if (r == 0) { snprintf(err, err_len, "Pico hung up - its telnet may be stuck, try power-cycling the Pico"); return false; }
    if (r < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
      snprintf(err, err_len, "read failed (errno %d)", errno);
      return false;
    }
    n += r;
    strip_telnet(b->raw, n, b->clean);
    int cut = find_prompt(b->clean, prompts);
    if (cut >= 0) {
      b->clean[cut] = 0;
      return true;
    }
  }
  snprintf(err, err_len, "Pico did not answer - try power-cycling the Pico");
  return false;
}

static int telnet_connect(bufs_t *b, char *err, size_t err_len) {
  struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res = NULL;
  const char *h = learned[0] ? learned : host;
  int rc = getaddrinfo(h, "23", &hints, &res);
  if (rc != 0 || !res) {
    snprintf(err, err_len, "cannot find the Pico (%s): is it on this network?", h);
    return -1;
  }
  char addr[16];
  inet_ntoa_r(((struct sockaddr_in *)res->ai_addr)->sin_addr, addr, sizeof(addr));
  int s = socket(AF_INET, SOCK_STREAM, 0);
  struct timeval tv = {.tv_sec = 5};
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  if (connect(s, res->ai_addr, res->ai_addrlen) != 0) {
    snprintf(err, err_len, "cannot reach the Pico at %s (is the PC launcher or PuTTY connected?)", addr);
    close(s);
    freeaddrinfo(res);
    return -1;
  }
  freeaddrinfo(res);
  int one = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  if (!telnet_read(s, b, 5000, err, err_len, 1)) {  // the banner
    close(s);
    return -1;
  }
  // no console messages in this session's replies (Pico ble2b56+; an older one says "unknown command")
  static const char quiet[] = {'q', 'u', 'i', 'e', 't', 13, 10};
  if (send(s, quiet, sizeof(quiet), 0) != (int)sizeof(quiet) || !telnet_read(s, b, 5000, err, err_len, 1)) {
    close(s);
    return -1;
  }
  return s;
}

// One session per command: the Pico drops idle telnet clients after ~13 s and serves only one.
static bool command_telnet(const char *line, bufs_t *b, char *reply, size_t reply_len, char *err, size_t err_len,
                           uint32_t timeout_ms) {
  int s = telnet_connect(b, err, err_len);
  if (s < 0) return false;
  char out[1024];
  int n = snprintf(out, sizeof(out), "%s\r\n", line);
  if (n >= (int)sizeof(out)) n = -1;
  bool ok = false;
  if (n < 0 || send(s, out, n, 0) != n) snprintf(err, err_len, "send failed");
  else if (telnet_read(s, b, timeout_ms, err, err_len, prompts_of(line))) {
    make_reply(line, b->clean, reply, reply_len);
    ok = true;
  }
  close(s);
  return ok;
}

// ---- Bluetooth ----

// Passes each complete line of the reply so far (from b->clean, from `*emitted` on) to on_line, cleaned as
// make_reply() does: without our echo, trimmed, no empty lines. done: the prompt has come, so the rest is a line too.
static void emit_lines(bufs_t *b, size_t *emitted, const char *echo, bool done, pico_line_fn on_line, void *ctx) {
  size_t len = strlen(b->clean);
  while (*emitted < len) {
    char *start = b->clean + *emitted, *nl = strchr(start, '\n');
    if (!nl && !done) break;
    size_t l = nl ? (size_t)(nl - start) : len - *emitted;
    *emitted += l + (nl ? 1 : 0);
    char line[256];
    if (l >= sizeof(line)) l = sizeof(line) - 1;
    memcpy(line, start, l);
    line[l] = 0;
    char *t = line;
    size_t el = strlen(echo);
    // only a whole-word match is our echo: "name: <system name>" starts with the command `name` (2026-11-18)
    if (el && strncmp(t, echo, el) == 0 && (t[el] == 0 || isspace((unsigned char)t[el]))) t += el;
    while (*t == ' ' || *t == '\t') t++;
    size_t tl = strlen(t);
    while (tl && (t[tl - 1] == ' ' || t[tl - 1] == '\t')) t[--tl] = 0;
    if (tl) on_line(t, ctx);
  }
}

static bool ble_read(bufs_t *b, uint32_t timeout_ms, char *err, size_t err_len, const char *echo, pico_line_fn on_line,
                     void *ctx) {
  size_t n = 0, emitted = 0;
  b->raw[0] = 0;
  int64_t end = now_us() + (int64_t)timeout_ms * 1000;
  while (now_us() < end) {
    n = ble_take(b->raw, n, sizeof(b->raw));
    strip_telnet(b->raw, n, b->clean);
    int cut = find_prompt(b->clean, prompts_of(echo));
    if (cut >= 0) b->clean[cut] = 0;
    if (on_line) emit_lines(b, &emitted, echo, cut >= 0, on_line, ctx);
    if (cut >= 0) return true;
    if (!ble_connected()) { snprintf(err, err_len, "the Bluetooth link to the Pico dropped"); return false; }
    if (n >= RAW_MAX) { snprintf(err, err_len, "reply too long"); return false; }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  snprintf(err, err_len, "Pico did not answer over Bluetooth - try power-cycling the Pico");
  return false;
}

static bool command_ble(const char *line, bufs_t *b, char *reply, size_t reply_len, char *err, size_t err_len,
                        uint32_t timeout_ms, sent_t *sent, pico_line_fn on_line, void *ctx) {
  *sent = NOT_SENT;
  if (!ble_connected()) {
    if (!ble_connect(ble_want, err, err_len)) return false;  // nothing sent: the caller may use telnet
    if (!ble_read(b, 3000, err, err_len, "", NULL, NULL)) {  // the banner
      ble_disconnect();
      return false;
    }
    ble_timing_t t = ble_last_timing();
    ESP_LOGI(TAG, "Bluetooth: connected to %s (scan %u ms, connect %u ms, discover %u ms)", ble_address(),
             (unsigned)t.scan_ms, (unsigned)t.connect_ms, (unsigned)t.discover_ms);
  }
  ble_take(b->raw, 0, sizeof(b->raw));  // anything left from before
  char out[1024];
  int n = snprintf(out, sizeof(out), "%s\r\n", line);
  if (n >= (int)sizeof(out)) n = -1;
  if (n < 0 || !ble_write(out, n)) {
    snprintf(err, err_len, "send over Bluetooth failed");
    return false;
  }
  *sent = SENT;  // from here on the command may have run
  if (!ble_read(b, timeout_ms, err, err_len, line, on_line, ctx)) {
    ble_disconnect();
    return false;
  }
  make_reply(line, b->clean, reply, reply_len);
  return true;
}

// ---- the command ----

static bool command_locked(const char *line, bufs_t *b, char *reply, size_t reply_len, char *err, size_t err_len,
                           uint32_t timeout_ms, pico_line_fn on_line, void *ctx) {
  bool try_ble = ble_ready() && (link_pref == PICO_LINK_BLE ||
                                 (link_pref == PICO_LINK_AUTO &&
                                  (ble_failed_at == 0 || now_us() - ble_failed_at > BLE_RETRY_AFTER_US || ble_connected())));
  if (try_ble) {
    sent_t sent;
    // A connect that fails before anything was sent is tried again (on the S3 screens one such refusal, seconds after a
    // good session, sent the command to telnet and a stale address, 2026-11-04).
    for (int attempt = 1; attempt <= BLE_CONNECT_TRIES; attempt++) {
      if (command_ble(line, b, reply, reply_len, err, err_len, timeout_ms, &sent, on_line, ctx)) {
        used = "Bluetooth";
        ble_failed_at = 0;
        return true;
      }
      if (sent == SENT) return false;  // it may have run: never resent
      if (attempt < BLE_CONNECT_TRIES) {
        ESP_LOGW(TAG, "Bluetooth: %s - trying again", err);
        vTaskDelay(pdMS_TO_TICKS(500));
      }
    }
    if (link_pref == PICO_LINK_BLE) return false;  // Bluetooth was demanded
    ble_failed_at = now_us();
    ESP_LOGW(TAG, "Bluetooth: %s - using telnet", err);
  } else if (link_pref == PICO_LINK_BLE) {
    snprintf(err, err_len, "Bluetooth is not running");
    return false;
  }
  err[0] = 0;
  if (command_telnet(line, b, reply, reply_len, err, err_len, timeout_ms)) {
    used = "WiFi";
    return true;
  }
  return false;
}

bool pico_command(const char *line, char *reply, size_t reply_len, char *err, size_t err_len, uint32_t timeout_ms) {
  return pico_command_lines(line, reply, reply_len, err, err_len, timeout_ms, NULL, NULL);
}

bool pico_command_lines(const char *line, char *reply, size_t reply_len, char *err, size_t err_len, uint32_t timeout_ms,
                        pico_line_fn on_line, void *ctx) {
  bufs_t *b = malloc(sizeof(bufs_t));
  if (!b) {
    snprintf(err, err_len, "out of memory");
    return false;
  }
  reply[0] = err[0] = 0;
  lock();
  bool ok = command_locked(line, b, reply, reply_len, err, err_len, timeout_ms, on_line, ctx);
  unlock();
  free(b);
  if (!ok) ESP_LOGW(TAG, "'%s': %s", line, err);
  return ok;
}

void pico_lock(void) { lock(); }
void pico_unlock(void) { unlock(); }

void pico_retry_ble(void) {
  lock();
  ble_failed_at = 0;
  unlock();
}

void pico_close(void) {
  lock();
  ble_disconnect();
  unlock();
}
