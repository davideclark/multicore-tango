/* usbstick.c: a USB stick in the hat's socket (multicore-tango), only ever read. The command "usb": what is in it; "usb read <file>": reads a
 * whole file, with its CRC-32 (zlib's) and the time. For updates (docs/rescue.md). */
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
  } else if(!strcasecmp(what, "read") && name[0]) {
    struct { FIL file; uint8_t buf[BUF]; } *m = pvPortMalloc(sizeof(*m));
    if(m) {
      read_file(name, &m->file, m->buf, out, size);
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
