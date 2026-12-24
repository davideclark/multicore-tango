/* Favourite titles, one list per system on the Tang's card, shared by every client (amiga-tango, 2026-12-05).
 *
 * A title is named as the pad mappings name it: <section>/<number>, the fixed card entry number (web/esp32-ids.json,
 * the screens' .idx id), e.g. games/1583, demos/12, workbench/3. Games, demos, utilities and Workbench alike.
 *
 * Shell (telnet and the screens' Bluetooth link):
 *   fav                    the list: one "fav <title>" line each, then "OK <n>"
 *   fav add <title>        marks it ("OK", also when it already was)
 *   fav remove <title>     unmarks it ("OK", also when it was not)
 * File: /sd/Launcher/favorites.txt, one title per line, written whole through a .new file and a rename, so a power
 * cut never leaves half a list. Older Picos answer "unknown command": the clients then keep their own list. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "favs.h"
#include "sdc.h"

#define FAVS_FILE  CARD_MOUNTPOINT "/Launcher/favorites.txt"
#define ACORN_FAVS CARD_MOUNTPOINT "/Launcher/acorn/favorites.txt"    /* "fav acorn ..." (multicore-tango) */
#define FAVS_MAX   16384                 /* about 1300 titles of "games/1234" */

static bool good_title(const char *t) {
  const char *slash = strchr(t, '/');
  if(!slash || slash == t || slash - t > 12 || !slash[1] || strlen(slash + 1) > 6) return false;
  for(const char *c = t; c < slash; c++)
    if(*c < 'a' || *c > 'z') return false;
  for(const char *c = slash + 1; *c; c++)
    if(*c < '0' || *c > '9') return false;
  return true;
}

/* the whole file into a new buffer (NUL-terminated; empty if there is none); NULL if out of memory or unreadable */
static char *read_all(const char *file, FRESULT *res) {
  char *text = pvPortMalloc(FAVS_MAX + 1);
  if(!text) { *res = FR_NOT_ENOUGH_CORE; return NULL; }
  FIL f;
  UINT got = 0;
  sdc_lock_read();
  FRESULT r = f_open(&f, file, FA_READ);
  if(r == FR_OK) {
    r = f_read(&f, text, FAVS_MAX, &got);
    f_close(&f);
  }
  sdc_unlock();
  if(r == FR_NO_FILE || r == FR_NO_PATH) { got = 0; r = FR_OK; }
  *res = r;
  if(r != FR_OK) { vPortFree(text); return NULL; }
  text[got] = '\0';
  return text;
}

static FRESULT write_all(const char *file, const char *text, size_t len) {
  char tmp[64];
  snprintf(tmp, sizeof(tmp), "%s.new", file);
  FIL f;
  UINT done = 0;
  sdc_lock();
  FRESULT r = f_mkdir(CARD_MOUNTPOINT "/Launcher");
  if(r == FR_OK || r == FR_EXIST) r = f_open(&f, tmp, FA_CREATE_ALWAYS | FA_WRITE);
  if(r == FR_OK) {
    r = f_write(&f, text, (UINT)len, &done);
    FRESULT c = f_close(&f);
    if(r == FR_OK && done != len) r = FR_DISK_ERR;
    if(r == FR_OK) r = c;
  }
  if(r == FR_OK) {
    FRESULT u = f_unlink(file);
    r = (u == FR_OK || u == FR_NO_FILE) ? f_rename(tmp, file) : u;
  }
  if(r != FR_OK) f_unlink(tmp);
  sdc_unlock();
  return r;
}

void favs_command(const char *args, favs_out_fn out, void *ctx) {
  static SemaphoreHandle_t lock;        /* one change at a time (telnet and Bluetooth at once) */
  char verb[8] = "", title[24] = "", line[96];
  const char *file = FAVS_FILE;
  int skip = 0;
  int n = sscanf(args, "%7s %n%23s", verb, &skip, title);
  if(n >= 1 && !strcmp(verb, "acorn")) {
    file = ACORN_FAVS;
    verb[0] = title[0] = '\0';
    n = sscanf(args + skip, "%7s %23s", verb, title);
  }
  bool add = n >= 1 && !strcmp(verb, "add"), del = n >= 1 && !strcmp(verb, "remove");
  if(n >= 1 && !add && !del) { out(ctx, "usage: fav [add|remove <section>/<number>]\r\n"); return; }
  if((add || del) && (n != 2 || !good_title(title))) {
    out(ctx, "ERROR: title must be <section>/<number>, e.g. games/17\r\n");
    return;
  }
  if(!lock) {
    vTaskSuspendAll();
    if(!lock) lock = xSemaphoreCreateMutex();
    xTaskResumeAll();
  }
  xSemaphoreTake(lock, portMAX_DELAY);
  FRESULT r;
  char *text = read_all(file, &r);
  if(!text) {
    xSemaphoreGive(lock);
    snprintf(line, sizeof(line), "ERROR: cannot read %s (%d)\r\n", file, (int)r);
    out(ctx, line);
    return;
  }
  if(!add && !del) {                    /* the list */
    int count = 0;
    for(char *t = strtok(text, "\r\n"); t; t = strtok(NULL, "\r\n"))
      if(good_title(t)) {
        snprintf(line, sizeof(line), "fav %s\r\n", t);
        out(ctx, line);
        count++;
      }
    vPortFree(text);
    xSemaphoreGive(lock);
    snprintf(line, sizeof(line), "OK %d\r\n", count);
    out(ctx, line);
    return;
  }
  /* the new list: every other title kept in its order, this one added at the end or left out */
  char *outbuf = pvPortMalloc(FAVS_MAX + 32);
  if(!outbuf) {
    vPortFree(text);
    xSemaphoreGive(lock);
    out(ctx, "ERROR: out of memory\r\n");
    return;
  }
  size_t len = 0;
  bool had = false;
  for(char *t = strtok(text, "\r\n"); t; t = strtok(NULL, "\r\n")) {
    if(!good_title(t)) continue;
    if(!strcmp(t, title)) { had = true; if(del) continue; }
    if(len + strlen(t) + 2 > FAVS_MAX) break;
    len += (size_t)snprintf(outbuf + len, FAVS_MAX + 32 - len, "%s\n", t);
  }
  vPortFree(text);
  if(add && !had) {
    if(len + strlen(title) + 2 > FAVS_MAX) {
      vPortFree(outbuf);
      xSemaphoreGive(lock);
      out(ctx, "ERROR: the favourites list is full\r\n");
      return;
    }
    len += (size_t)snprintf(outbuf + len, FAVS_MAX + 32 - len, "%s\n", title);
  }
  r = (add != had || (del && had)) ? write_all(file, outbuf, len) : FR_OK;   /* no change: no write */
  vPortFree(outbuf);
  xSemaphoreGive(lock);
  if(r != FR_OK) {
    snprintf(line, sizeof(line), "ERROR: cannot write %s (%d)\r\n", file, (int)r);
    out(ctx, line);
  } else
    out(ctx, "OK\r\n");
}
