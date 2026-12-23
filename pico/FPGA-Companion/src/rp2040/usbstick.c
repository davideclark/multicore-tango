/* usbstick.c: a USB stick in the hat's socket (multicore-tango), only ever read. The command "usb": what is in it; "usb read <file>": reads a
 * whole file, with its CRC-32 (zlib's) and the time;
 * "usb write <address> <file>". For updates (docs/rescue.md). */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "task.h"
#include "ff.h"

#include "../mcu_hw.h"
#include "rescue.h"

#define BUF 4096

static FATFS *stick;             // taken from the heap when first needed

// the menu mounts a stick when it comes, but in the rescue core there is no menu
static FRESULT mounted(void) {
  FATFS *f;
  DWORD n;
  if(!mcu_hw_usb_msc_present()) return FR_NOT_READY;
  FRESULT r = f_getfree("/usb", &n, &f);
  if(r == FR_NOT_ENABLED || r == FR_NO_FILESYSTEM) {
    if(!stick && !(stick = pvPortMalloc(sizeof(FATFS)))) return FR_NOT_ENOUGH_CORE;
    r = f_mount(stick, "/usb", 1);
  }
  return r;
}

static void read_file(const char *name, FIL *file, uint8_t *buf, char *out, int size) {
  char path[72];
  snprintf(path, sizeof(path), "/usb/%s", name);
  FRESULT r = f_open(file, path, FA_READ);
  if(r != FR_OK) {
    snprintf(out, size, "ERROR: %s: %d\r\n", name, r);
    return;
  }
  uint32_t crc = 0, total = 0, reading = 0;
  UINT n = 0;
  do {
    TickType_t t = xTaskGetTickCount();
    r = f_read(file, buf, BUF, &n);
    reading += xTaskGetTickCount() - t;
    crc = rescue_crc32(crc, buf, n);
    total += n;
  } while(r == FR_OK && n == BUF);
  bool whole = r == FR_OK && total == f_size(file);
  f_close(file);
  reading *= portTICK_PERIOD_MS;
  snprintf(out, size, "%s %lu bytes, crc %08lx, %lu ms, %lu KB/s%s\r\n", whole ? "OK" : "ERROR", (unsigned long)total, (unsigned long)crc, (unsigned long)reading,
           (unsigned long)(reading ? (uint64_t)total * 1000 / 1024 / reading : 0), whole ? "" : ": reading failed");
}

/* "usb write <address> <file>", in the rescue core: a file into an empty part of the Tang's flash (docs/flash-layout.md), 64 KB at a time:
 * erase, write, compare by checksum. */
static bool empty_area(uint32_t from, uint32_t to) {
  return (from >= 0x4f0000 && to <= 0x5d0000) || (from >= 0x740000 && to <= 0x780000);
}

static void write_file(uint32_t addr, const char *name, FIL *file, uint8_t *buf, char *out, int size) {
  char path[72];
  snprintf(path, sizeof(path), "/usb/%s", name);
  FRESULT r = f_open(file, path, FA_READ);
  if(r != FR_OK) {
    snprintf(out, size, "ERROR: %s: %d\r\n", name, r);
    return;
  }
  uint32_t total = f_size(file), at = 0, all = 0;
  const char *wrong = NULL;
  int code = 0;
  TickType_t t0 = xTaskGetTickCount();
  if((addr & 0xffff) || !total || total > 0x800000 || !empty_area(addr, addr + total)) wrong = "not in an empty part";
  while(!wrong && at < total) {
    uint32_t block = 0, len = 0, got = 0;
    if((code = rescue_erase(addr + at))) { wrong = "erase"; break; }
    while(!wrong && len < 0x10000 && at + len < total) {
      UINT n = 0, want = total - at - len < BUF ? total - at - len : BUF;
      if((code = f_read(file, buf, BUF, &n)) || n != want) { wrong = "reading the stick"; break; }
      all = rescue_crc32(all, buf, n);
      memset(buf + n, 0xff, BUF - n);                       // the rest of the last page stays erased
      UINT pages = (n + 255) & ~255u;
      for(UINT i = 0; i < pages; i += 256)
        if((code = rescue_write(addr + at + len + i, buf + i))) { wrong = "write"; break; }
      block = rescue_crc32(block, buf, pages);
      len += pages;
    }
    if(!wrong && ((code = rescue_crc(addr + at, len, &got)) || got != block)) wrong = "compare";
    at += 0x10000;
    char line[46];
    snprintf(line, sizeof(line), "Writing: %lu of %lu KB   ", (unsigned long)((at < total ? at : total) / 1024), (unsigned long)(total / 1024));
    rescue_text(14, 2, line);
  }
  f_close(file);
  rescue_text(14, 2, wrong ? "Not written.                  " : "Written and compared.         ");
  uint32_t ms = (xTaskGetTickCount() - t0) * portTICK_PERIOD_MS;
  if(wrong) snprintf(out, size, "ERROR: %s (%d) at %06lx\r\n", wrong, code, (unsigned long)(addr + at));
  else snprintf(out, size, "OK %lu bytes at %06lx, crc %08lx, %lu ms\r\n", (unsigned long)total, (unsigned long)addr, (unsigned long)all, (unsigned long)ms);
}

void usbstick_cmd(const char *args, char *out, int size) {
  char what[8] = { 0 }, name[64] = { 0 };
  sscanf(args, "%7s %63[^\r\n]", what, name);
  FRESULT r = mounted();
  uint16_t vid = 0, pid = 0;
  uint32_t sectors = mcu_hw_usb_msc_info(&vid, &pid);
  if(!sectors) {
    snprintf(out, size, "ERROR: no stick\r\n");
  } else if(r != FR_OK) {
    snprintf(out, size, "ERROR: stick %04x:%04x, %lu MB: file system error %d (FAT32 needed)\r\n", vid, pid, (unsigned long)(sectors / 2048), r);
  } else if((!strcasecmp(what, "read") || !strcasecmp(what, "write")) && name[0]) {
    unsigned long addr = 0;
    int skip = 0;
    if(!strcasecmp(what, "write") && (sscanf(name, "%lx %n", &addr, &skip) != 1 || !name[skip] || !rescue_here())) {
      snprintf(out, size, rescue_here() ? "usage: usb write <address> <file>\r\n" : "ERROR: only in the rescue core (rescue start)\r\n");
      return;
    }
    struct { FIL file; uint8_t buf[BUF]; } *m = pvPortMalloc(sizeof(*m));
    if(m) {
      if(skip) write_file(addr, name + skip, &m->file, m->buf, out, size);
      else read_file(name, &m->file, m->buf, out, size);
      vPortFree(m);
    } else snprintf(out, size, "ERROR: no memory\r\n");
  } else {
    int len = snprintf(out, size, "stick %04x:%04x, %lu MB\r\n", vid, pid, (unsigned long)(sectors / 2048));
    DIR d;
    FILINFO i;
    if((r = f_opendir(&d, "/usb/")) == FR_OK) {
      while((r = f_readdir(&d, &i)) == FR_OK && i.fname[0] && len < size - 90)
        if(!(i.fattrib & (AM_HID | AM_SYS))) len += snprintf(out + len, size - len, "%10lu %.60s%s\r\n", (unsigned long)i.fsize, i.fname, i.fattrib & AM_DIR ? "/" : "");
      f_closedir(&d);
    }
    if(r != FR_OK) snprintf(out + len, size - len, "ERROR: %d\r\n", r);
  }
}
