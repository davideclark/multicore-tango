/* rescue.c: the Pico's side of the rescue core (multicore-tango, fpga/rescue/rescue.v, docs/rescue.md): the core at the start of the
 * Tang's flash, the only one that writes that flash. acorn_hop() goes past it at a normal start, or stays in it once when asked
 * ("rescue start"). Commands over Bluetooth: "rescue" and "flash". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "../mcu_hw.h"
#include "acorn.h"
#include "rescue.h"

#define TARGET 0x42             // the core's own commands; the others are in rescue.v's list
#define C_INFO 0
#define C_STATUS 1
#define C_STAY 2
#define C_ERASE 3
#define C_WRITE 4
#define C_CRC 5
#define C_TEXT 6
#define FREE_FROM 0x740000u     // unused in the layout (docs/flash-layout.md): the only place "flash test" writes
#define FREE_TO   0x780000u

static bool here;               // the rescue core runs and stays

bool rescue_here(void) { return here; }

uint32_t rescue_crc32(uint32_t crc, const uint8_t *p, size_t n) {       // zlib's; start with 0
  static const uint32_t t[16] = {
    0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
    0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c };
  crc = ~crc;
  while(n--) {
    crc ^= *p++;
    crc = (crc >> 4) ^ t[crc & 15];
    crc = (crc >> 4) ^ t[crc & 15];
  }
  return ~crc;
}

static void begin(uint8_t cmd) {
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(TARGET);
  mcu_hw_spi_tx_u08(cmd);
}

static bool info(uint8_t b[9]) {
  begin(C_INFO);
  mcu_hw_spi_tx_u08(0);
  for(int i = 0; i < 9; i++) b[i] = mcu_hw_spi_tx_u08(0);
  mcu_hw_spi_end();
  return b[0] == 'R';
}

static int status(uint32_t *crc) {
  uint8_t b[5];
  begin(C_STATUS);
  mcu_hw_spi_tx_u08(0);
  for(int i = 0; i < 5; i++) b[i] = mcu_hw_spi_tx_u08(0);
  mcu_hw_spi_end();
  if(crc) *crc = (uint32_t)b[1] << 24 | b[2] << 16 | b[3] << 8 | b[4];
  return b[0];
}

// one command that takes time: sends it with its checksum and waits for the result (0 = done, see rescue.v; 100 = no answer)
static int run(uint8_t cmd, uint32_t addr, const uint8_t *data, size_t n, uint32_t *crc, int ms) {
  uint8_t head[3] = { addr >> 16, addr >> 8, addr };
  uint32_t c = rescue_crc32(rescue_crc32(0, head, 3), data, n);
  uint8_t tail[4] = { c >> 24, c >> 16, c >> 8, c };
  begin(cmd);
  for(int i = 0; i < 3; i++) mcu_hw_spi_tx_u08(head[i]);
  for(size_t i = 0; i < n; i++) mcu_hw_spi_tx_u08(data[i]);
  for(int i = 0; i < 4; i++) mcu_hw_spi_tx_u08(tail[i]);
  mcu_hw_spi_end();
  TickType_t t0 = xTaskGetTickCount();
  int r;
  while((r = status(crc)) == 1) {
    if(xTaskGetTickCount() - t0 > pdMS_TO_TICKS(ms)) return 100;
    if(cmd != C_WRITE) vTaskDelay(pdMS_TO_TICKS(2));                    // a page takes about 1 ms: no pause
  }
  return r;
}

int rescue_erase(uint32_t addr) { return run(C_ERASE, addr, NULL, 0, NULL, 6000); }
int rescue_write(uint32_t addr, const uint8_t page[256]) { return run(C_WRITE, addr, page, 256, NULL, 6000); }
int rescue_crc(uint32_t addr, uint32_t len, uint32_t *crc) {
  uint8_t n[3] = { len >> 16, len >> 8, len };
  return run(C_CRC, addr, n, 3, crc, 12000);
}

void rescue_text(int row, int col, const char *s) {
  int at = row * 64 + col;
  begin(C_TEXT);
  mcu_hw_spi_tx_u08(at >> 8);
  mcu_hw_spi_tx_u08(at);
  for(; *s && col < 45; s++, col++) mcu_hw_spi_tx_u08(*s);
  mcu_hw_spi_end();
}

// the lines under the title: what the user should do
void rescue_advice(const char *a, const char *b, const char *c) {
  const char *const t[3] = { a, b, c };
  char line[44];
  for(int i = 0; i < 3; i++) {
    snprintf(line, sizeof(line), "%-43s", t[i]);
    rescue_text(6 + i, 2, line);
  }
}

// acorn_hop(): this is the rescue core and it is wanted. False: it didn't take it
bool rescue_enter(void) {
  uint8_t b[9];
  begin(C_STAY);
  mcu_hw_spi_tx_u08(0x5a);
  mcu_hw_spi_end();
  vTaskDelay(1);
  if(!info(b) || !(b[2] & 1)) return false;
  here = true;
  char s[46];
  rescue_text(2, 2, "Multicore update and recovery");
  snprintf(s, sizeof(s), "Ver %d, flash chip %02x %02x %02x", b[1], b[3], b[4], b[5]);
  rescue_text(4, 2, s);
  rescue_advice("Please wait for updates to finish, or", "power off and on to return to the last", "run machine.");
  return true;
}

static const char *result(int r) {
  static const char *const t[] = { "done", "busy", "refused: not allowed there", "checksum of the command wrong", "not aligned", "the flash chip did not finish" };
  return r >= 0 && r < 6 ? t[r] : "no answer";
}

// erase one 64 KB block of the unused area, write a pattern, compare, erase again
static void test(uint32_t addr, char *out, int size) {
  static uint8_t page[256];
  if(addr < FREE_FROM || addr >= FREE_TO || (addr & 0xffff)) {
    snprintf(out, size, "ERROR: only 740000, 750000, 760000 or 770000\r\n");
    return;
  }
  uint32_t want = 0, got = 0, x = addr | 1, crc;
  TickType_t t0 = xTaskGetTickCount();
  int r = rescue_erase(addr);
  TickType_t t1 = xTaskGetTickCount();
  for(uint32_t a = 0; !r && a < 0x10000; a += 256) {
    for(int i = 0; i < 256; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; page[i] = (uint8_t)x; }
    want = rescue_crc32(want, page, 256);
    r = rescue_write(addr + a, page);
  }
  TickType_t t2 = xTaskGetTickCount();
  if(!r) r = rescue_crc(addr, 0x10000, &got);
  TickType_t t3 = xTaskGetTickCount();
  int again = rescue_erase(addr);
  memset(page, 0xff, sizeof(page));
  uint32_t blank = 0;
  for(int i = 0; i < 256; i++) blank = rescue_crc32(blank, page, 256);
  int e = again ? again : rescue_crc(addr, 0x10000, &crc);
  bool ok = !r && got == want && !e && crc == blank;
  snprintf(out, size, "%s: %s; written %08lx, read %08lx; erased again: %s\r\nerase %lu ms, write 64 KB %lu ms, read %lu ms\r\n", ok ? "OK" : "ERROR", result(r),
           (unsigned long)want, (unsigned long)got, e ? result(e) : crc == blank ? "yes" : "NOT empty",
           (unsigned long)((t1 - t0) * portTICK_PERIOD_MS), (unsigned long)((t2 - t1) * portTICK_PERIOD_MS), (unsigned long)((t3 - t2) * portTICK_PERIOD_MS));
}

void rescue_flash_cmd(const char *args, char *out, int size) {
  char what[8] = { 0 }, a[12] = { 0 }, l[12] = { 0 };
  sscanf(args, "%7s %11s %11s", what, a, l);
  uint32_t addr = strtoul(a, NULL, 16), len = strtoul(l, NULL, 16), crc = 0;
  if(!here) {
    snprintf(out, size, "ERROR: only in the rescue core (rescue start)\r\n");
  } else if(!strcasecmp(what, "info")) {
    uint8_t b[9];
    if(info(b)) snprintf(out, size, "rescue core version %d\r\nflash chip %02x %02x %02x\r\nnever writes below %02x%02x%02x\r\n", b[1], b[3], b[4], b[5], b[6], b[7], b[8]);
    else snprintf(out, size, "ERROR: no answer\r\n");
  } else if(!strcasecmp(what, "crc") && a[0] && len && len <= 0x800000 && addr < 0x800000) {
    int r = rescue_crc(addr, len, &crc);
    if(r) snprintf(out, size, "ERROR: %s\r\n", result(r));
    else snprintf(out, size, "OK %06lx %lx %08lx\r\n", (unsigned long)addr, (unsigned long)len, (unsigned long)crc);
  } else if(!strcasecmp(what, "refuse")) {
    // the core must refuse its own area by itself: nothing here checks the address
    int r0 = rescue_erase(0), r1 = rescue_erase(0x080000);
    snprintf(out, size, "%s: erase 000000: %s; erase 080000: %s\r\n", r0 == 2 && r1 == 2 ? "OK" : "ERROR", result(r0), result(r1));
  } else if(!strcasecmp(what, "test") && a[0]) {
    test(addr, out, size);
  } else {
    snprintf(out, size, "usage: flash info | crc <address> <length> | test <740000-770000> | refuse   (hex)\r\n");
  }
}
