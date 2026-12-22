/*
  wifi_ctl.c

  'wifi status | list | scan | add | forget | connect | join | log'. status, list, scan and log
  only look; add and forget change the saved network list in config.ini; connect and join change
  the network the Pico is on (join saves the network only if it joined).

  The keeper (bottom) keeps the Pico on a saved network: at boot and after a link drop it scans and
  joins the strongest saved network in range. Every join, drop and scan it makes, and every join a
  shell command makes, goes to the WiFi log ('wifi log').

  Passwords are never printed: nothing needs to read one back.
*/

#if defined(PICO_RP2040) || defined(PICO_RP2350)
#ifdef ENABLE_WIFI

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdbool.h>

#include <stdarg.h>
#include <time.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "debug.h"
#include "pico/cyw43_arch.h"
#include "lwip/netif.h"

#include "wifi_ctl.h"
#include "inifile.h"

// small read-only accessors in rp2040/mcu_hw.c
extern bool mcu_hw_wifi_present(void);
extern const char *mcu_hw_wifi_ssid(void);        // NULL unless joined
extern const char *mcu_hw_wifi_auth_str(int authmode);
extern int mcu_hw_wifi_join_quiet(const char *ssid, const char *key, uint32_t timeout_ms);   // 0 or PICO_ERROR_*
extern bool mcu_hw_local_time(time_t *t);       // false until SNTP has set the time

#define JOIN_TIMEOUT_MS 25000
#define JOIN_TRIES      3       // a join that times out is tried again (phone hotspots), see join_with_revert()

volatile bool wifi_ctl_join_abort;

// ---------- the WiFi log: the last WIFI_LOG_LINES events, in RAM (nothing is written to the card) ----------
#define WIFI_LOG_LINES 40
#define WIFI_LOG_LEN   128
static char wlog[WIFI_LOG_LINES][WIFI_LOG_LEN];
static int wlog_next, wlog_count;
static SemaphoreHandle_t wlog_mutex, join_lock;
static volatile bool shell_busy;    // a shell command holds join_lock

void wifi_log(const char *fmt, ...) {
  char msg[WIFI_LOG_LEN - 12];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  debugf("WiFi: %s", msg);
  if(!wlog_mutex) return;

  char stamp[12];
  time_t t;
  if(mcu_hw_local_time(&t)) {
    struct tm tm;
    gmtime_r(&t, &tm);              // already local time (see sntp_set_system_time)
    snprintf(stamp, sizeof(stamp), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
  } else {                          // before SNTP: the time since start
    unsigned long s = xTaskGetTickCount() / configTICK_RATE_HZ;
    snprintf(stamp, sizeof(stamp), "+%lu:%02lu:%02lu", s / 3600, (s / 60) % 60, s % 60);
  }
  xSemaphoreTake(wlog_mutex, portMAX_DELAY);
  snprintf(wlog[wlog_next], WIFI_LOG_LEN, "%s %s", stamp, msg);
  wlog_next = (wlog_next + 1) % WIFI_LOG_LINES;
  if(wlog_count < WIFI_LOG_LINES) wlog_count++;
  xSemaphoreGive(wlog_mutex);
}

void wifi_ctl_init(void) {
  if(!wlog_mutex) wlog_mutex = xSemaphoreCreateMutex();
  if(!join_lock) join_lock = xSemaphoreCreateMutex();
  wifi_log("WiFi started");
}

// A shell command that scans or joins: stop the keeper's join (wifi_join() sees the flag within
// 10 ms; a scan of the keeper's runs to its end, a few seconds) and hold the lock until done.
static void shell_begin(void) {
  if(!join_lock) return;
  shell_busy = true;
  wifi_ctl_join_abort = true;
  xSemaphoreTake(join_lock, portMAX_DELAY);
  wifi_ctl_join_abort = false;
}

static void shell_end(void) {
  if(!join_lock) return;
  xSemaphoreGive(join_lock);
  shell_busy = false;
}

static const char *short_error(int err) {
  switch(err) {
  case PICO_ERROR_BADAUTH:        return "wrong password";
  case PICO_ERROR_TIMEOUT:        return "no answer";
  case PICO_ERROR_CONNECT_FAILED: return "refused";
  default:                        return "failed";
  }
}

static int link_rssi(void) {
  int32_t rssi = 0;
  return cyw43_wifi_get_rssi(&cyw43_state, &rssi) == 0 ? (int)rssi : 0;
}

// One join, logged with how long it took: "<who>: joined 'x' in 12.3 s, 192.168.1.68, -45 dBm (try 1 of 3)"
static int logged_join(const char *who, const char *ssid, const char *pass, int attempt, int tries) {
  TickType_t t0 = xTaskGetTickCount();
  int err = mcu_hw_wifi_join_quiet(ssid, pass, JOIN_TIMEOUT_MS);
  unsigned ms = (unsigned)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS);
  if(!err)
    wifi_log("%s: joined '%s' in %u.%u s, %s, %d dBm (try %d of %d)", who, ssid, ms / 1000, (ms % 1000) / 100,
	     ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])), link_rssi(), attempt, tries);
  else if(wifi_ctl_join_abort)
    wifi_log("%s: '%s' stopped after %u.%u s for a command", who, ssid, ms / 1000, (ms % 1000) / 100);
  else
    wifi_log("%s: '%s' %s after %u.%u s (error %d, try %d of %d)", who, ssid, short_error(err),
	     ms / 1000, (ms % 1000) / 100, err, attempt, tries);
  return err;
}


#define SCAN_MAX 16          // networks kept from a scan (the strongest)
#define SCAN_TIMEOUT_MS 10000

typedef struct {
  char ssid[33];
  int16_t rssi;
  uint8_t channel, auth;
} net_t;

struct scan_ctx {
  net_t *list;
  int n;
};

// is this SSID one of the saved networks? Returns its 1-based position, or 0.
static int saved_index(const char *ssid) {
  const char *s;
  for(int i = 0; (s = inifile_config_get_str_n("wifi", "ssid", i)) != NULL; i++)
    if(!strcmp(s, ssid)) return i + 1;
  return 0;
}

// called from the cyw43 context for every access point seen: only copy, never block or print
static int scan_cb(void *env, const cyw43_ev_scan_result_t *r) {
  struct scan_ctx *c = env;
  if(!r || !r->ssid_len) return 0;                 // hidden network
  int len = r->ssid_len < 32 ? r->ssid_len : 32;

  // the same network is seen once per access point: keep the strongest
  for(int i = 0; i < c->n; i++)
    if(strlen(c->list[i].ssid) == (size_t)len && !memcmp(c->list[i].ssid, r->ssid, len)) {
      if(r->rssi > c->list[i].rssi) {
	c->list[i].rssi = r->rssi;
	c->list[i].channel = r->channel;
	c->list[i].auth = r->auth_mode;
      }
      return 0;
    }

  int slot = c->n;
  if(c->n < SCAN_MAX) {
    c->n++;
  } else {                                         // full: replace the weakest if this one is stronger
    slot = 0;
    for(int i = 1; i < SCAN_MAX; i++)
      if(c->list[i].rssi < c->list[slot].rssi) slot = i;
    if(r->rssi <= c->list[slot].rssi) return 0;
  }
  memcpy(c->list[slot].ssid, r->ssid, len);
  c->list[slot].ssid[len] = '\0';
  c->list[slot].rssi = r->rssi;
  c->list[slot].channel = r->channel;
  c->list[slot].auth = r->auth_mode;
  return 0;
}

static void cmd_status(wifi_out_fn out, void *ctx) {
  int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
  if(link != CYW43_LINK_UP) {
    char line[64];
    snprintf(line, sizeof(line), "not connected (link status %d)\r\n", link);
    out(ctx, line);
    return;
  }

  int32_t rssi = 0;
  bool have_rssi = (cyw43_wifi_get_rssi(&cyw43_state, &rssi) == 0);
  const char *ssid = mcu_hw_wifi_ssid();
  char line[112];
  snprintf(line, sizeof(line), "connected: %s  %s",
	   ssid ? ssid : "(network not recorded)",
	   ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])));
  out(ctx, line);
  if(have_rssi) {
    snprintf(line, sizeof(line), "  %d dBm", (int)rssi);
    out(ctx, line);
  }
  out(ctx, "\r\n");
}

static void cmd_list(wifi_out_fn out, void *ctx) {
  int n = inifile_config_num_entries("wifi", "ssid");
  if(!n) {
    out(ctx, "no saved networks\r\n");
    return;
  }

  const char *now = mcu_hw_wifi_ssid();
  for(int i = 0; i < n; i++) {
    const char *ssid = inifile_config_get_str_n("wifi", "ssid", i);
    bool has_pass = inifile_config_get_str_n("wifi", "pass", i) != NULL;
    char line[112];
    snprintf(line, sizeof(line), "%2d%c %s%s\r\n", i + 1,
	     (now && ssid && !strcmp(now, ssid)) ? '*' : ' ', ssid ? ssid : "?",
	     has_pass ? "" : "   (no password)");
    out(ctx, line);
  }
  out(ctx, "(* = connected)\r\n");
}

// Scan and return the networks in range, strongest first, as a heap block the caller frees with
// vPortFree(). NULL (after saying why) if the scan could not run or did not finish.
static net_t *scan_sorted(int *count, wifi_out_fn out, void *ctx) {
  // The scan calls back into scan_cb() until it is over, so the context must outlive this
  // function if the wait ever gives up: it lives on the heap and is only freed after a
  // scan that really finished.
  struct scan_ctx *sc = pvPortMalloc(sizeof(*sc));
  net_t *list = pvPortMalloc(SCAN_MAX * sizeof(net_t));
  if(!sc || !list) {
    out(ctx, "ERROR: out of memory\r\n");
    if(sc) vPortFree(sc);
    if(list) vPortFree(list);
    return NULL;
  }
  sc->list = list;
  sc->n = 0;

  cyw43_wifi_scan_options_t opts = { 0 };
  if(cyw43_wifi_scan(&cyw43_state, &opts, sc, scan_cb)) {
    out(ctx, "ERROR: scan not possible right now (another scan running?)\r\n");
    vPortFree(list);
    vPortFree(sc);
    return NULL;
  }

  out(ctx, "scanning...\r\n");
  TickType_t start = xTaskGetTickCount();
  while(cyw43_wifi_scan_active(&cyw43_state)) {
    if(xTaskGetTickCount() - start > pdMS_TO_TICKS(SCAN_TIMEOUT_MS)) {
      // give up waiting, but leak the context (about 700 bytes) instead of freeing memory
      // the scan may still write to
      out(ctx, "ERROR: scan did not finish\r\n");
      return NULL;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }

  // strongest first
  for(int i = 1; i < sc->n; i++) {
    net_t t = list[i];
    int j = i - 1;
    while(j >= 0 && list[j].rssi < t.rssi) { list[j + 1] = list[j]; j--; }
    list[j + 1] = t;
  }

  *count = sc->n;
  vPortFree(sc);
  return list;
}

// wifi log: the last WiFi events, oldest first
static void cmd_log(wifi_out_fn out, void *ctx) {
  if(!wlog_mutex || !wlog_count) {
    out(ctx, "the WiFi log is empty\r\n");
    return;
  }
  xSemaphoreTake(wlog_mutex, portMAX_DELAY);
  int start = (wlog_next - wlog_count + WIFI_LOG_LINES) % WIFI_LOG_LINES;
  for(int i = 0; i < wlog_count; i++) {
    out(ctx, wlog[(start + i) % WIFI_LOG_LINES]);
    out(ctx, "\r\n");
  }
  xSemaphoreGive(wlog_mutex);
  char line[64];
  snprintf(line, sizeof(line), "(the last %d WiFi events, kept until power-off)\r\n", wlog_count);
  out(ctx, line);
}

static void cmd_scan(wifi_out_fn out, void *ctx) {
  int n = 0;
  net_t *list = scan_sorted(&n, out, ctx);
  if(!list) return;

  if(!n) out(ctx, "no networks found\r\n");
  for(int i = 0; i < n; i++) {
    char line[112];
    snprintf(line, sizeof(line), "%-32s %4d dBm  ch %2d  %-14s%s\r\n", list[i].ssid,
	     (int)list[i].rssi, (int)list[i].channel, mcu_hw_wifi_auth_str(list[i].auth),
	     saved_index(list[i].ssid) ? "  [saved]" : "");
    out(ctx, line);
  }
  vPortFree(list);
}

// One argument: "in quotes, with \" and \\ for a quote or a backslash", or a bare word. Returns the
// position after it, or NULL if it is missing, malformed or does not fit in dst.
static const char *next_arg(const char *p, char *dst, size_t max) {
  while(*p == ' ') p++;
  if(!*p) return NULL;
  size_t n = 0;
  if(*p == '"') {
    p++;
    while(*p && *p != '"') {
      if(*p == '\\' && (p[1] == '"' || p[1] == '\\')) p++;
      if(n + 1 >= max) return NULL;
      dst[n++] = *p++;
    }
    if(*p != '"') return NULL;                       // no closing quote
    p++;
  } else {
    while(*p && *p != ' ') {
      if(n + 1 >= max) return NULL;
      dst[n++] = *p++;
    }
  }
  dst[n] = '\0';
  return p;
}

static bool only_spaces(const char *p) {
  while(*p == ' ') p++;
  return !*p;
}

static const char *save_error(int r) {
  switch(r) {
  case INIFILE_WIFI_ERR_FULL:
    return "ERROR: the list is full (10 networks), forget one first\r\n";
  case INIFILE_WIFI_ERR_NOTFOUND:
    return "ERROR: no such saved network\r\n";
  case INIFILE_WIFI_ERR_BADCHAR:
    return "ERROR: SSID 1 to 32 and password 8 to 63 characters, no ';', no space at either end\r\n";
  case INIFILE_WIFI_ERR_INCONSISTENT:
    return "ERROR: config.ini has a different number of SSID and PASS lines, fix it by hand first\r\n";
  case INIFILE_WIFI_ERR_MEM:
    return "ERROR: out of memory\r\n";
  default:
    return "ERROR: config.ini could not be updated\r\n";
  }
}

// wifi add "<ssid>" "<password>": save a network, or change the password of a saved one. Does not connect.
static void cmd_add(const char *args, wifi_out_fn out, void *ctx) {
  char ssid[40], pass[72];                           // longer than allowed, so a too long one is refused, not cut
  const char *p = next_arg(args, ssid, sizeof(ssid));
  p = p ? next_arg(p, pass, sizeof(pass)) : NULL;
  if(!p || !only_spaces(p)) {
    out(ctx, "usage: wifi add \"<ssid>\" \"<password>\"\r\n");
    return;
  }
  int r = inifile_wifi_save(ssid, pass);
  out(ctx, r == INIFILE_WIFI_OK ? "OK\r\n" : save_error(r));
}

// wifi forget "<ssid>": remove a saved network (a connection already up stays up)
static void cmd_forget(const char *args, wifi_out_fn out, void *ctx) {
  char ssid[40];
  const char *p = next_arg(args, ssid, sizeof(ssid));
  if(!p || !only_spaces(p)) {
    out(ctx, "usage: wifi forget \"<ssid>\"\r\n");
    return;
  }
  int r = inifile_wifi_forget(ssid);
  out(ctx, r == INIFILE_WIFI_OK ? "OK\r\n" : save_error(r));
}

static const char *join_error_text(int err) {
  switch(err) {
  case PICO_ERROR_BADAUTH:  return "wrong password";
  case PICO_ERROR_TIMEOUT:  return "no answer (wrong password, WPA2 only, or out of range)";
  default:                  return "the join failed";
  }
}

// the password of a saved network, or NULL if it is not saved
static const char *saved_pass(const char *ssid) {
  int k = saved_index(ssid);
  return k ? inifile_config_get_str_n("wifi", "pass", k - 1) : NULL;
}

// Join a network. If that fails, go back to the one we were on (when it is saved, so its password
// is known). Returns true if the new network was joined. Over WiFi telnet the session of a join to a
// different network is lost; over Bluetooth it is not.
static bool join_with_revert(const char *ssid, const char *pass, wifi_out_fn out, void *ctx) {
  char prev[33] = "";
  const char *cur = mcu_hw_wifi_ssid();
  if(cur) { strncpy(prev, cur, sizeof(prev) - 1); prev[sizeof(prev) - 1] = '\0'; }

  char line[128];
  snprintf(line, sizeof(line), "joining %s...\r\n", ssid);
  out(ctx, line);

  // A phone hotspot often lets the first join or two time out: try again, saying so. Not after a wrong
  // password, which would fail the same way.
  int err = logged_join("command", ssid, pass, 1, JOIN_TRIES);
  for(int attempt = 2; attempt <= JOIN_TRIES && (err == PICO_ERROR_TIMEOUT || err == PICO_ERROR_CONNECT_FAILED); attempt++) {
    snprintf(line, sizeof(line), "no answer from %s, trying again (%d of %d)...\r\n", ssid, attempt, JOIN_TRIES);
    out(ctx, line);
    vTaskDelay(pdMS_TO_TICKS(1000));
    err = logged_join("command", ssid, pass, attempt, JOIN_TRIES);
  }
  if(!err) {
    // a second look: a join that fails late (the chip reports BADAUTH after the first "up") must never
    // be reported as done, and above all never saved
    vTaskDelay(pdMS_TO_TICKS(1500));
    if(cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) == CYW43_LINK_UP) {
      cmd_status(out, ctx);
      return true;
    }
    wifi_log("command: '%s' dropped again within 1.5 s: wrong password", ssid);
    err = PICO_ERROR_BADAUTH;
  }

  snprintf(line, sizeof(line), "ERROR: could not join %s: %s\r\n", ssid, join_error_text(err));
  out(ctx, line);

  // Go back to where we were if that network is saved. Not when we only tried the saved login of that
  // same network (a retry would fail the same way); but a different password for the same name does go back.
  const char *prev_pass = prev[0] ? saved_pass(prev) : NULL;
  if(prev_pass && (strcmp(prev, ssid) || strcmp(prev_pass, pass))) {
    snprintf(line, sizeof(line), "going back to %s...\r\n", prev);
    out(ctx, line);
    if(logged_join("going back", prev, prev_pass, 1, 1)) out(ctx, "ERROR: could not go back either\r\n");
    else cmd_status(out, ctx);
  }
  return false;
}

// wifi connect ["<ssid>"]: join a saved network, or the strongest saved one in range
static void cmd_connect(const char *args, wifi_out_fn out, void *ctx) {
  char ssid[40];
  if(only_spaces(args)) {
    int n = 0;
    net_t *list = scan_sorted(&n, out, ctx);
    if(!list) return;
    const char *pick = NULL;
    for(int i = 0; i < n && !pick; i++)
      if(saved_pass(list[i].ssid)) pick = list[i].ssid;
    if(!pick) {
      vPortFree(list);
      out(ctx, "ERROR: none of the saved networks is in range\r\n");
      return;
    }
    strncpy(ssid, pick, sizeof(ssid) - 1);
    ssid[sizeof(ssid) - 1] = '\0';
    vPortFree(list);
  } else {
    const char *p = next_arg(args, ssid, sizeof(ssid));
    if(!p || !only_spaces(p)) {
      out(ctx, "usage: wifi connect [\"<ssid>\"]\r\n");
      return;
    }
  }

  const char *pass = saved_pass(ssid);
  if(!pass) {
    out(ctx, "ERROR: not a saved network (use wifi join to try a new one)\r\n");
    return;
  }
  if(join_with_revert(ssid, pass, out, ctx)) out(ctx, "OK\r\n");
}

// wifi join "<ssid>" "<password>": try a new network, and save it only if it joined, so a typo can
// never replace a working entry
static void cmd_join(const char *args, wifi_out_fn out, void *ctx) {
  char ssid[40], pass[72];
  const char *p = next_arg(args, ssid, sizeof(ssid));
  p = p ? next_arg(p, pass, sizeof(pass)) : NULL;
  if(!p || !only_spaces(p)) {
    out(ctx, "usage: wifi join \"<ssid>\" \"<password>\"\r\n");
    return;
  }
  if(!join_with_revert(ssid, pass, out, ctx)) return;
  wifi_ctl_keeper_start();             // no-op if it runs already

  const char *old = saved_pass(ssid);
  if(!old || strcmp(old, pass)) {
    int r = inifile_wifi_save(ssid, pass);
    if(r != INIFILE_WIFI_OK) {
      out(ctx, "NOTE: joined, but not saved: ");
      out(ctx, save_error(r) + 7);                 // the message without its "ERROR: "
    }
  }
  out(ctx, "OK\r\n");
}

void wifi_ctl_command(const char *args, wifi_out_fn out, void *ctx) {
  while(*args == ' ') args++;

  if(!mcu_hw_wifi_present()) {
    out(ctx, "ERROR: this setup has no WiFi\r\n");
    return;
  }

  if(!*args || !strncasecmp(args, "status", 6)) cmd_status(out, ctx);
  else if(!strncasecmp(args, "list", 4))        cmd_list(out, ctx);
  else if(!strncasecmp(args, "log", 3))         cmd_log(out, ctx);
  else if(!strncasecmp(args, "scan", 4))        { shell_begin(); cmd_scan(out, ctx); shell_end(); }
  else if(!strncasecmp(args, "add", 3))         cmd_add(args + 3, out, ctx);
  else if(!strncasecmp(args, "forget", 6))      cmd_forget(args + 6, out, ctx);
  else if(!strncasecmp(args, "connect", 7))     { shell_begin(); cmd_connect(args + 7, out, ctx); shell_end(); }
  else if(!strncasecmp(args, "join", 4))        { shell_begin(); cmd_join(args + 4, out, ctx); shell_end(); }
  else out(ctx, "usage: wifi [status|list|scan|add|forget|connect|join|log]\r\n");
}

// ---------- the keeper ----------
#define KEEP_GRACE_MS      10000    // after a drop the chip may rejoin the same network by itself
#define KEEP_RETRY_MIN_MS  15000    // no saved network joined: wait 15 s, 30 s, ... up to 2 minutes
#define KEEP_RETRY_MAX_MS  120000
#define KEEP_TRIES         2        // per network and round: a sleeping phone hotspot ignores the first

static TaskHandle_t keeper;

// messages of scan_sorted() for the log, not for a screen
static void keeper_out(__attribute__((unused)) void *ctx, const char *s) {
  if(!strncmp(s, "scanning", 8)) return;
  char b[96];
  strncpy(b, s, sizeof(b) - 1);
  b[sizeof(b) - 1] = '\0';
  b[strcspn(b, "\r\n")] = '\0';
  wifi_log("%s", b);
}

// One round: scan, then the saved networks in range, strongest first. True if one was joined.
static bool keeper_round(const char *who) {
  int n = 0;
  net_t *list = scan_sorted(&n, keeper_out, NULL);
  if(!list) return false;

  char seen[96] = "";
  int saved = 0;
  for(int i = 0; i < n; i++)
    if(saved_pass(list[i].ssid)) {
      size_t l = strlen(seen);
      snprintf(seen + l, sizeof(seen) - l, "%s'%s' %d", saved ? ", " : "", list[i].ssid, (int)list[i].rssi);
      saved++;
    }
  wifi_log("%s: scan: %d network%s, saved in range: %s", who, n, n == 1 ? "" : "s", saved ? seen : "none");

  bool ok = false;
  for(int i = 0; i < n && !ok; i++) {
    const char *pass = saved_pass(list[i].ssid);
    if(!pass) continue;
    for(int t = 1; t <= KEEP_TRIES; t++) {
      int err = logged_join(who, list[i].ssid, pass, t, KEEP_TRIES);
      if(!err) { ok = true; break; }
      if(wifi_ctl_join_abort) { vPortFree(list); return false; }   // a shell command takes over
      if(err == PICO_ERROR_BADAUTH) break;                          // the same password fails the same way
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  }
  vPortFree(list);
  return ok;
}

static void keeper_task(__attribute__((unused)) void *p) {
  const char *who = "start";
  bool first = true, was_up = false;
  char on[33] = "";
  TickType_t down_since = xTaskGetTickCount(), next_try = 0;
  int fails = 0;

  for(;;) {
    TickType_t now = xTaskGetTickCount();
    int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    bool up = link == CYW43_LINK_UP;

    if(shell_busy) {                   // a command is changing the network: watch only, from its result
      was_up = false;
      on[0] = '\0';                  // its join is logged by the command, not as 'link back'
      down_since = now;
      first = false;
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if(up) {
      const char *s = mcu_hw_wifi_ssid();
      if(!was_up && on[0] && s && !strcmp(s, on))
	wifi_log("link back on '%s' after %lu s (the chip rejoined by itself)", on,
		 (unsigned long)((now - down_since) / configTICK_RATE_HZ));
      if(s) { strncpy(on, s, sizeof(on) - 1); on[sizeof(on) - 1] = '\0'; }
      was_up = true;
      fails = 0;
      who = "reconnect";
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    if(was_up) {
      wifi_log("link lost on '%s' (link status %d)", on, link);
      was_up = false;
      down_since = now;
    }
    // after a drop, give the chip a moment to rejoin by itself; at boot go at once
    if(!first && now - down_since < pdMS_TO_TICKS(KEEP_GRACE_MS)) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
    if(fails && (int32_t)(now - next_try) < 0) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
    if(xSemaphoreTake(join_lock, 0) != pdTRUE) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }

    bool ok = keeper_round(who);
    bool aborted = wifi_ctl_join_abort;
    xSemaphoreGive(join_lock);
    first = false;
    if(ok) {
      const char *s = mcu_hw_wifi_ssid();
      if(s) { strncpy(on, s, sizeof(on) - 1); on[sizeof(on) - 1] = '\0'; }
      was_up = true;
      fails = 0;
      who = "reconnect";
      continue;
    }
    if(aborted) continue;              // the shell command decides now
    fails++;
    uint32_t wait = KEEP_RETRY_MIN_MS * (uint32_t)fails;
    if(wait > KEEP_RETRY_MAX_MS) wait = KEEP_RETRY_MAX_MS;
    wifi_log("%s: no saved network joined, next try in %lu s", who, (unsigned long)(wait / 1000));
    next_try = xTaskGetTickCount() + pdMS_TO_TICKS(wait);
  }
}

void wifi_ctl_keeper_start(void) {
  if(keeper || !join_lock) return;
  wifi_log("keeper started: %d saved network%s", inifile_config_num_entries("wifi", "ssid"),
	   inifile_config_num_entries("wifi", "ssid") == 1 ? "" : "s");
  if(xTaskCreate(keeper_task, "wifi_keeper", 1024, NULL, configMAX_PRIORITIES - 10, &keeper) != pdPASS) {
    keeper = NULL;
    wifi_log("keeper: no memory for its task");
  }
}

#endif // ENABLE_WIFI
#endif // PICO
