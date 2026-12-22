// The system's name: see ../sysname.h
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "../debug.h"
#include "../inifile.h"
#include "../mcu_hw.h"
#include "../sysname.h"
#include "ble_link.h"

#define DEFAULT_HOST "amiga-pico"

static char cur_display[SYSNAME_MAX + 1];                  // "" = unnamed
static char cur_host[SYSNAME_HOST_MAX + 1] = DEFAULT_HOST;

static bool host_ok(const char *n) {
  size_t len = n ? strlen(n) : 0;
  bool ok = len > 0 && len <= SYSNAME_HOST_MAX && n[0] != '-' && n[len - 1] != '-';
  for(size_t i = 0; ok && i < len; i++) ok = isalnum((unsigned char)n[i]) || n[i] == '-';
  return ok;
}

// 1-20 characters of letters, digits, spaces and '-', at least one letter or digit, no space at either end
static bool display_ok(const char *s) {
  size_t n = strlen(s);
  bool any = false;
  if(n < 1 || n > SYSNAME_MAX || s[0] == ' ' || s[n - 1] == ' ') return false;
  for(size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if(isalnum(c)) any = true;
    else if(c != ' ' && c != '-') return false;
  }
  return any;
}

// "Lounge Amiga" -> lounge-amiga: lower case, spaces to '-', runs of '-' as one, none at either end
static void make_host(const char *display, char *host) {
  size_t o = 0;
  for(const char *p = display; *p && o < SYSNAME_HOST_MAX; p++) {
    unsigned char c = (unsigned char)*p;
    if(isalnum(c)) host[o++] = (char)tolower(c);
    else if(o && host[o - 1] != '-') host[o++] = '-';
  }
  while(o && host[o - 1] == '-') o--;
  host[o] = '\0';
}

static void store(const char *display, const char *host) {
  taskENTER_CRITICAL();
  snprintf(cur_display, sizeof(cur_display), "%s", display);
  snprintf(cur_host, sizeof(cur_host), "%s", host);
  taskEXIT_CRITICAL();
}

void sysname_get(char display[SYSNAME_MAX + 1], char host[SYSNAME_HOST_MAX + 1]) {
  taskENTER_CRITICAL();
  if(display) memcpy(display, cur_display, SYSNAME_MAX + 1);
  if(host) memcpy(host, cur_host, SYSNAME_HOST_MAX + 1);
  taskEXIT_CRITICAL();
}

bool sysname_named(void) {
  char d[SYSNAME_MAX + 1];
  sysname_get(d, NULL);
  return d[0] != '\0';
}

void sysname_load(void) {
  const char *d = inifile_config_has("network", "name") ? inifile_config_get_str("network", "name") : NULL;
  const char *h = inifile_config_has("network", "hostname") ? inifile_config_get_str("network", "hostname") : NULL;
  if(d && !display_ok(d)) {
    debugf("name: ignoring [NETWORK] NAME '%s' (1-%d letters, digits, spaces or -)", d, SYSNAME_MAX);
    d = NULL;
  }
  if(h && !host_ok(h)) {
    debugf("name: ignoring [NETWORK] HOSTNAME '%s'", h);
    h = NULL;
  }
  store(d ? d : "", h ? h : DEFAULT_HOST);
  debugf("name: '%s', host %s.local", d ? d : "(none)", h ? h : DEFAULT_HOST);
  ble_link_set_name(d, d != NULL);
}

int sysname_set(const char *display, char *err, size_t err_len) {
  char host[SYSNAME_HOST_MAX + 1];
  if(!display_ok(display)) {
    snprintf(err, err_len, "a name is 1-%d letters, digits, spaces or -", SYSNAME_MAX);
    return -1;
  }
  make_host(display, host);
  const char *keys[] = { "NAME", "HOSTNAME" }, *values[] = { display, host };
  int r = inifile_config_set_strs("NETWORK", 2, keys, values);
  if(r != INIFILE_WIFI_OK) {
    snprintf(err, err_len, "could not save config.ini (%d)", r);
    return -1;
  }
  store(display, host);
  debugf("name: now '%s', host %s.local", display, host);
  ble_link_set_name(display, true);
  mcu_hw_mdns_rename();
  return 0;
}
