/* update.c: updates of the Tang's flash from a USB stick (docs/updates.md). The machine only shows the file and notes that an update is
 * wanted; checking all of it and writing is done here in the rescue core, which any power-on comes back to until it is finished. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "task.h"
#include "ff.h"

#include "../mcu_hw.h"
#include "acorn.h"
#include "rescue.h"
#include "picohalf.h"
#include "../bluetooth.h"

#define HEAD   4096
#define PARTS  12
#define LAYOUT 1
#define BOARD  "tangnano20k-dualdb9"

// docs/flash-layout.md. Nothing outside these is ever written; the rescue core's own area is not one of them
static const struct { const char *name; uint32_t at, room; } areas[] = {
  { "amiga", 0x090000, 0xe0000 }, { "beeb", 0x170000, 0xe0000 }, { "master", 0x250000, 0xe0000 }, { "electron", 0x330000, 0xe0000 },
  { "atom", 0x410000, 0xe0000 }, { "c64", 0x4f0000, 0xe0000 }, { "acorn-roms", 0x5d0000, 0x88000 }, { "c64-roms", 0x660000, 0x20000 },
  { "kick31", 0x680000, 0x80000 }, { "kick13", 0x700000, 0x40000 }, { "kick204", 0x780000, 0x80000 },
  { "pico", 0, PICO_HALF_ROOM }                                // the last: the Pico's own firmware, not in the Tang's flash
};
#define AREAS (int)(sizeof(areas) / sizeof(areas[0]))
#define PICO (AREAS - 1)

typedef struct {
  int release, count;
  char text[81];
  struct { int area; uint32_t len, crc, place; } part[PARTS];
} header_t;

typedef struct { FIL file; header_t h; uint8_t buf[HEAD + 1]; } work_t;

static volatile bool busy;
bool update_busy(void) { return busy; }

// NULL or why not
static const char *parse(char *s, uint32_t size, header_t *h) {
  memset(h, 0, sizeof(*h));
  char *end = strstr(s, "\nend ");
  if(strncmp(s, "MULTICORE-UPDATE ", 17)) return "not an update file";
  if(atoi(s + 17) != 1) return "made for a newer firmware";
  if(!end || strtoul(end + 5, NULL, 16) != rescue_crc32(0, (uint8_t *)s, end + 1 - s)) return "damaged: header";
  end[1] = 0;
  bool board = false, layout = false, sign = false;
  uint32_t place = HEAD;
  char *save = NULL;
  strtok_r(s, "\n", &save);
  for(char *l; (l = strtok_r(NULL, "\n", &save)); ) {
    char name[16];
    unsigned long at, len, crc, pos;
    if(!strncmp(l, "release ", 8)) h->release = atoi(l + 8);
    else if(!strncmp(l, "text ", 5)) snprintf(h->text, sizeof(h->text), "%s", l + 5);
    else if(!strncmp(l, "board ", 6)) board = !strcmp(l + 6, BOARD);
    else if(!strncmp(l, "layout ", 7)) layout = atoi(l + 7) == LAYOUT;
    else if(!strncmp(l, "signature ", 10)) sign = !strcmp(l + 10, "none");
    else if(sscanf(l, "part %15s %lx %lx %lx %lx", name, &at, &len, &crc, &pos) == 5) {
      int a = 0;
      while(a < AREAS && strcmp(areas[a].name, name)) a++;
      if(a == AREAS) return "a part this firmware doesn't know";
      if(at != areas[a].at || !len || len > areas[a].room) return "a part doesn't fit this board's flash layout";
      for(int i = 0; i < h->count; i++) if(h->part[i].area == a) return "a part is in it twice";
      if(h->count == PARTS) return "too many parts";
      if(pos != place || pos + len > size) return "damaged: not complete";
      place += (len + HEAD - 1) / HEAD * HEAD;
      h->part[h->count].area = a;
      h->part[h->count].len = len;
      h->part[h->count].crc = crc;
      h->part[h->count++].place = pos;
    } else return "made for a newer firmware";
  }
  if(!board) return "for another kind of board";
  if(!layout) return "for another flash layout";
  if(!sign) return "signed: needs a newer firmware";
  if(h->release < 1 || h->release > 63 || !h->count) return "damaged: nothing in it";
  return NULL;
}

// finds the one update file, opens it and reads its header
static const char *open_file(work_t *w, bool again) {
  DIR d;
  FILINFO i;
  char path[200] = { 0 };
  int found = 0;
  if(!mcu_hw_usb_msc_present()) return "no stick";
  if(usbstick_mount(again) != FR_OK) return "the stick can't be read (FAT32 needed)";
  if(f_opendir(&d, "/usb/") != FR_OK) return "the stick can't be read";
  while(f_readdir(&d, &i) == FR_OK && i.fname[0]) {
    size_t n = strlen(i.fname);
    if((i.fattrib & (AM_DIR | AM_HID | AM_SYS)) || n < 5 || i.fname[0] == '.' || strcasecmp(i.fname + n - 4, ".tup")) continue;
    found++;
    if(n > 180) return "the update file's name is too long";
    snprintf(path, sizeof(path), "/usb/%s", i.fname);
  }
  f_closedir(&d);
  if(!found) return "no update file (.tup) on the stick";
  if(found > 1) return "more than one update file on the stick";
  if(f_open(&w->file, path, FA_READ) != FR_OK) return "the update file can't be opened";
  UINT n = 0;
  const char *wrong = "damaged: not complete";
  if(f_read(&w->file, w->buf, HEAD, &n) == FR_OK && n == HEAD) {
    w->buf[HEAD] = 0;
    wrong = parse((char *)w->buf, f_size(&w->file), &w->h);
  }
  if(wrong) f_close(&w->file);
  return wrong;
}

static void show(int row, const char *s) {
  char line[44];
  snprintf(line, sizeof(line), "%-42s", s);
  rescue_text(row, 2, line);
}

static const char *part_name;
static int part_no, part_of;
static const char *doing = "Writing";
static void progress(uint32_t done, uint32_t len) {
  char line[80];
  snprintf(line, sizeof(line), "%s %s (%d of %d): %d%%", doing, part_name, part_no, part_of, (int)(done / 1024 * 100 / ((len + 1023) / 1024)));
  show(15, line);
}

static bool same(const header_t *h, int i) {
  uint32_t crc;
  if(h->part[i].area == PICO) return pico_half() >= 0 && !pico_half_trial(false) && pico_half_crc(false, h->part[i].len) == h->part[i].crc;
  return !rescue_crc(areas[h->part[i].area].at, h->part[i].len, &crc) && crc == h->part[i].crc;
}

static int pico_part(const header_t *h) {
  for(int i = 0; i < h->count; i++) if(h->part[i].area == PICO) return i;
  return -1;
}

/* The Pico's own firmware, before anything else: into the half that isn't running, then a restart into it. It confirms itself in trial();
 * if it doesn't, this firmware is back, finds it there unconfirmed and doesn't try again until the next "update start". */
static const char *install_pico(work_t *w, int i) {
  int major = 0, minor = 0, was_major = 0, was_minor = 0;
  uint32_t len = w->h.part[i].len;
  if(pico_half() < 0) return "this Pico isn't prepared yet";
  if(pico_half_trial(true) && pico_half_crc(true, len) == w->h.part[i].crc) return "new Pico firmware didn't start";
  bool failed;
  doing = "Preparing";
  if(pico_half_erase(len, &failed, progress) && !failed) mcu_hw_reset();       // the stick is asleep now; after the start it goes on here
  doing = "Writing";
  if(failed) return "erasing the Pico's flash";
  for(uint32_t at = 0; at < len; at += HEAD) {
    UINT n = 0, want = len - at < HEAD ? len - at : HEAD;
    if(f_lseek(&w->file, w->h.part[i].place + at) != FR_OK || f_read(&w->file, w->buf, want, &n) != FR_OK || n != want) return "reading the stick";
    memset(w->buf + n, 0xff, HEAD - n);
    if(!at) {
      if(!pico_image_version(w->buf, &major, &minor)) return "not a firmware for this Pico";
      pico_half_version(false, &was_major, &was_minor);
      // only a higher number: for a lower one the chip erases the old firmware before it has confirmed the new one, and a power cut
      // between the two would leave the Pico with none (found in test_update.py)
      if(major < was_major || (major == was_major && minor <= was_minor)) return "Pico firmware isn't a newer one";
    }
    if(!pico_half_write(at, w->buf)) return "writing the Pico's flash";
    if(!(at & 0xffff)) progress(at, len);
  }
  if(pico_half_crc(true, len) != w->h.part[i].crc) return "comparing the Pico's flash";
  show(15, "Starting the new Pico firmware");
  acorn_trace("starting Pico firmware %d.%d", major, minor);
  vTaskDelay(pdMS_TO_TICKS(500));
  pico_half_start();
  vTaskDelay(pdMS_TO_TICKS(3000));
  return "restarting the Pico";
}

/* This firmware is on trial. It works if it got here, its settings and Bluetooth work, and it finds itself on the stick. If not, the end of
 * the chip's time limit brings the old one back; the restart below is only for the case that something switched the limit off. */
static void trial(work_t *w) {
  show(15, "Trying the new Pico firmware");
  bool ok = w && pico_half_fault() != 3 && acorn_rescue_flag() >= 2;
  for(int i = 0; ok && i < 60 && (!bluetooth_running() || !mcu_hw_usb_msc_present()); i++) vTaskDelay(pdMS_TO_TICKS(100));
  if(ok) ok = bluetooth_running() && !open_file(w, true);
  if(ok) {
    int i = pico_part(&w->h);
    f_close(&w->file);
    ok = i >= 0 && pico_half_crc(false, w->h.part[i].len) == w->h.part[i].crc && pico_half_confirm(w->buf);
  }
  acorn_trace(ok ? "this Pico firmware is confirmed" : "this Pico firmware is not confirmed");
  if(ok) {
    acorn_rescue_set(3);                                     // from here on the update has to be finished
    mcu_hw_reset();                                          // confirming erased a piece of flash: wakes the stick
  }
  vTaskDelay(pdMS_TO_TICKS(20000));
  mcu_hw_reset();
}

// the whole update; NULL or what went wrong
static const char *install(work_t *w) {
  const char *wrong = open_file(w, true);
  if(wrong) return wrong;
  char line[60];
  snprintf(line, sizeof(line), "Update %d", w->h.release);
  show(11, line);
  int cut = (int)strlen(w->h.text);                          // on two lines, broken at a space
  if(cut > 42) for(cut = 42; cut > 0 && w->h.text[cut] != ' '; cut--);
  if(cut == 0) cut = 42;
  snprintf(line, sizeof(line), "%.*s", cut, w->h.text);
  show(12, line);
  show(13, w->h.text[cut] ? w->h.text + cut + (w->h.text[cut] == ' ') : "");
  show(15, "Checking the update file");

  // all of it, before anything is erased
  for(int i = 0; !wrong && i < w->h.count; i++) {
    uint32_t crc = 0, left = w->h.part[i].len;
    if(f_lseek(&w->file, w->h.part[i].place) != FR_OK) wrong = "reading the stick";
    while(!wrong && left) {
      UINT n = 0, want = left < HEAD ? left : HEAD;
      if(f_read(&w->file, w->buf, want, &n) != FR_OK || n != want) wrong = "reading the stick";
      crc = rescue_crc32(crc, w->buf, n);
      left -= n;
    }
    if(!wrong && crc != w->h.part[i].crc) wrong = "damaged: a part's checksum";
  }

  int pico = pico_part(&w->h);
  if(!wrong && pico >= 0 && !same(&w->h, pico)) {
    part_name = "the Pico";
    part_no = part_of = 1;
    wrong = install_pico(w, pico);                           // comes back only if it went wrong
  }

  bool todo[PARTS];
  part_of = part_no = 0;
  for(int i = 0; i < w->h.count; i++) part_of += todo[i] = !wrong && !same(&w->h, i);
  if(!wrong && part_of && !acorn_rescue_set(3)) wrong = "the Pico can't note the update";
  if(!wrong && part_of && acorn_store_erased()) mcu_hw_reset();                // wakes the stick, then goes on
  for(int i = 0; !wrong && i < w->h.count; i++) {
    if(!todo[i]) continue;
    part_name = areas[w->h.part[i].area].name;
    part_no++;
    for(int go = 0; go < 3; go++) {                          // three tries
      uint32_t crc;
      progress(0, w->h.part[i].len);
      wrong = f_lseek(&w->file, w->h.part[i].place) != FR_OK ? "reading the stick"
                                                             : usbstick_put(&w->file, areas[w->h.part[i].area].at, w->h.part[i].len, w->buf, &crc, progress);
      if(!wrong && crc != w->h.part[i].crc) wrong = "reading the stick";
      if(!wrong || !mcu_hw_usb_msc_present()) break;
    }
  }
  if(!wrong) show(15, "Comparing everything once more");
  for(int i = 0; !wrong && i < w->h.count; i++) if(!same(&w->h, i)) wrong = "comparing the flash";
  f_close(&w->file);
  return wrong;
}

// in the rescue core. Without an update to do: only waits (the commands run elsewhere)
void update_run(__attribute__((unused)) void *p) {
  char line[100];
  if(pico_half_trial(false)) {
    busy = true;
    work_t *w = pvPortMalloc(sizeof(*w));
    trial(w);
    vPortFree(w);
  }
  for(;;) {
    while(acorn_rescue_flag() < 2) vTaskDelay(pdMS_TO_TICKS(200));
    busy = true;
    rescue_advice("Please wait for the update to finish.", "Don't switch off.", "");
    work_t *w = pvPortMalloc(sizeof(*w));
    for(int i = 0; i < 50 && !mcu_hw_usb_msc_present(); i++) vTaskDelay(pdMS_TO_TICKS(100));      // a stick needs a moment after the start
    const char *wrong = w ? install(w) : "no memory";
    int release = w ? w->h.release : 0;
    vPortFree(w);
    if(!wrong && acorn_update_done(release)) {
      show(15, "Finished. Starting the machine");
      acorn_trace("update finished");
      busy = false;
      vTaskDelay(pdMS_TO_TICKS(3000));
      acorn_machine_switch();
      continue;
    }
    if(!wrong) wrong = "the Pico can't note the end";
    acorn_trace("update: %s", wrong);
    snprintf(line, sizeof(line), "STOPPED: %s", wrong);
    show(15, line);
    bool begun = acorn_rescue_flag() == 3;
    if(!begun) {                                            // nothing erased yet: the machines are as they were
      acorn_rescue_set(0);
      rescue_advice("Nothing was changed. Power off and on to", "return to the last run machine.", "");
      busy = false;
      continue;
    }
    rescue_advice("The update is not finished. Take the stick", "out and put it in again, or power off", "and on.");
    busy = false;
    while(mcu_hw_usb_msc_present() && acorn_rescue_flag() == 3) vTaskDelay(pdMS_TO_TICKS(100));
    while(!mcu_hw_usb_msc_present() && acorn_rescue_flag() == 3) vTaskDelay(pdMS_TO_TICKS(100));
  }
}

const char *update_look(int *release, char *text) {
  if(busy) return "an update is being written";
  work_t *w = pvPortMalloc(sizeof(*w));
  const char *wrong = w ? open_file(w, false) : "no memory";
  if(!wrong) {
    f_close(&w->file);
    *release = w->h.release;
    strcpy(text, w->h.text);
  }
  vPortFree(w);
  return wrong;
}

bool update_cmd(const char *args, char *out, int size) {
  char what[8] = { 0 };
  int release = 0;
  sscanf(args, "%7s %d", what, &release);
  if(busy) {
    snprintf(out, size, "ERROR: an update is being written\r\n");
    return false;
  }
  if(what[0] && strcasecmp(what, "start")) {
    snprintf(out, size, "usage: update [start <release>]\r\n");
    return false;
  }
  work_t *w = pvPortMalloc(sizeof(*w));
  const char *wrong = w ? open_file(w, false) : "no memory";
  bool go = false;
  if(wrong && !what[0]) snprintf(out, size, "installed %d\r\nERROR: %s\r\n", acorn_update_installed(), wrong);
  else if(wrong) snprintf(out, size, "ERROR: %s\r\n", wrong);
  else {
    f_close(&w->file);
    if(!what[0]) {
      int n = snprintf(out, size, "installed %d\r\nrelease %d\r\ntext %s\r\n", acorn_update_installed(), w->h.release, w->h.text);
      for(int i = 0; i < w->h.count && n < size - 60; i++) n += snprintf(out + n, size - n, "part %s %lu\r\n", areas[w->h.part[i].area].name, (unsigned long)w->h.part[i].len);
    } else if(release != w->h.release) snprintf(out, size, "ERROR: the stick has release %d\r\n", w->h.release);
    // a Pico firmware that didn't start last time is tried afresh
    else if(pico_half_trial(true) && !pico_half_forget()) snprintf(out, size, "ERROR: the Pico's flash\r\n");
    else if(!acorn_rescue_set(acorn_rescue_flag() == 3 ? 3 : 2)) snprintf(out, size, "ERROR: not saved\r\n");
    else {
      snprintf(out, size, "OK: installing release %d\r\n", release);
      go = !rescue_here();                                  // there already: update_run() sees the note
    }
  }
  vPortFree(w);
  return go;
}
