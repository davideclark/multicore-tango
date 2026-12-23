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
int usbstick_mount(bool again) {
  FATFS *f;
  DWORD n;
  if(!mcu_hw_usb_msc_present()) return FR_NOT_READY;
  FRESULT r = again ? FR_NOT_ENABLED : f_getfree("/usb", &n, &f);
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

const char *usbstick_put(void *file, uint32_t addr, uint32_t len, uint8_t *buf, uint32_t *crc, void (*progress)(uint32_t, uint32_t)) {
  *crc = 0;
  for(uint32_t at = 0; at < len; at += 0x10000) {
    uint32_t block = 0, done = 0, got = 0;
    if(rescue_erase(addr + at)) return "erasing the flash";
    while(done < 0x10000 && at + done < len) {
      UINT n = 0, want = len - at - done < BUF ? len - at - done : BUF;
      if(f_read((FIL *)file, buf, want, &n) || n != want) return "reading the stick";
      *crc = rescue_crc32(*crc, buf, n);
      UINT pages = (n + 255) & ~255u;
      memset(buf + n, 0xff, pages - n);                     // the rest of the last page stays erased
      for(UINT i = 0; i < pages; i += 256) if(rescue_write(addr + at + done + i, buf + i)) return "writing the flash";
      block = rescue_crc32(block, buf, pages);
      done += pages;
    }
    if(rescue_crc(addr + at, done, &got) || got != block) return "comparing the flash";
    if(progress) progress(at + 0x10000 < len ? at + 0x10000 : len, len);
  }
  return NULL;
}

static void write_file(uint32_t addr, const char *name, FIL *file, uint8_t *buf, char *out, int size) {
  char path[72];
  snprintf(path, sizeof(path), "/usb/%s", name);
  FRESULT r = f_open(file, path, FA_READ);
  if(r != FR_OK) {
    snprintf(out, size, "ERROR: %s: %d\r\n", name, r);
    return;
  }
  uint32_t total = f_size(file), crc = 0;
  TickType_t t0 = xTaskGetTickCount();
  const char *wrong = (addr & 0xffff) || !total || total > 0x800000 || !empty_area(addr, addr + total) ? "not an empty part"
                                                                                          : usbstick_put(file, addr, total, buf, &crc, NULL);
  f_close(file);
  if(wrong) snprintf(out, size, "ERROR: %s\r\n", wrong);
  else snprintf(out, size, "OK %lu bytes at %06lx, crc %08lx, %lu ms\r\n", (unsigned long)total, (unsigned long)addr, (unsigned long)crc,
                (unsigned long)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS));
}

void usbstick_cmd(const char *args, char *out, int size) {
  char what[8] = { 0 }, name[64] = { 0 };
  sscanf(args, "%7s %63[^\r\n]", what, name);
  FRESULT r = usbstick_mount(false);
  uint16_t vid = 0, pid = 0;
  uint32_t sectors = mcu_hw_usb_msc_info(&vid, &pid);
  if(!strcasecmp(what, "fault")) {              // a test: lose so many packets of 64 bytes, after so many good ones
    int n = 0, after = 0;
    sscanf(name, "%d %d", &n, &after);
    mcu_hw_usb_msc_fault(n, after);
    snprintf(out, size, "OK: %d after %d\r\n", n, after);
  } else if(!sectors) {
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
    int len = snprintf(out, size, "stick %04x:%04x, %lu MB, %lu reads repeated\r\n", vid, pid, (unsigned long)(sectors / 2048), (unsigned long)mcu_hw_usb_msc_recovered());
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
