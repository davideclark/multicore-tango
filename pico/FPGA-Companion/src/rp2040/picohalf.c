/* picohalf.c: a new firmware for the Pico goes into the half of its flash that isn't running, is started once on trial and has to confirm
 * itself within the chip's time limit (docs/pico-updates.md). The chip's start-up ROM does the choosing: a firmware marked "try before you
 * buy" is only ever started by pico_half_start(). */
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"
#include "pico/flash.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#include "picohalf.h"
#include "rescue.h"

static const volatile char fault[] = "PICO-TEST-FAULT:0";
int pico_half_fault(void) { return fault[sizeof(fault) - 2] - '0'; }

#if PICO_RP2350
#include "pico/bootrom.h"
#include "boot/picoboot_constants.h"
#include "hardware/structs/qmi.h"

#define HALF_A 0x002000u
#define HALF_B 0x1f2000u
#define READ(at) ((const uint8_t *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + (at)))
#define PIECE 4096u

int pico_half(void) {
  uint32_t base = (qmi_hw->atrans[0] & 0xfff) * 4096;         // where the ROM has put address 0x10000000
  return base == HALF_A ? 0 : base == HALF_B ? 1 : -1;
}

static uint32_t start_of(bool other) { return (pico_half() == 1) != other ? HALF_B : HALF_A; }

// RP2350 data sheet, "Metadata Block Details": items between two markers. Where the firmware's flags are; 0 none
static uint32_t find(const uint8_t *p, int *major, int *minor) {
  uint32_t at = 0, flags = 0;
  bool version = false;
  while(at < 1024 && memcmp(p + at, "\xd3\xde\xff\xff", 4)) at += 4;
  if(at == 1024) return 0;
  for(at += 4; at < 2048 && (p[at] & 0x7f) != 0x7f; ) {
    if(p[at] == 0x42) flags = at + 2;
    if(p[at] == 0x48) {
      version = true;
      *minor = p[at + 4] | p[at + 5] << 8;
      *major = p[at + 6] | p[at + 7] << 8;
    }
    uint32_t words = p[at] & 0x80 ? p[at + 1] | p[at + 2] << 8 : p[at + 1];
    if(!words) return 0;
    at += words * 4;
  }
  return at < 2048 && version ? flags : 0;
}

#define TRIAL 0x80        // in the flags' second byte

uint32_t pico_half_crc(bool other, uint32_t len) {
  const uint8_t *p = READ(start_of(other));
  int a, b;
  uint32_t f = find(p, &a, &b), crc;
  if(!f || len <= PIECE) return rescue_crc32(0, p, len);
  uint8_t flag = p[f + 1] & ~TRIAL;
  crc = rescue_crc32(0, p, f + 1);
  crc = rescue_crc32(crc, &flag, 1);
  return rescue_crc32(crc, p + f + 2, len - f - 2);
}

bool pico_half_version(bool other, int *major, int *minor) { return find(READ(start_of(other)), major, minor) != 0; }

bool pico_half_trial(bool other) {
  int a, b;
  const uint8_t *p = READ(start_of(other));
  uint32_t f = pico_half() < 0 ? 0 : find(p, &a, &b);
  return f && (p[f + 1] & TRIAL);
}

bool pico_image_version(const uint8_t *first, int *major, int *minor) {
  uint32_t f = find(first, major, minor);
  return f && first[f] == 0x21 && first[f + 1] == 0x10;        // a program, ARM, secure, RP2350, not on trial
}

typedef struct { uint32_t at; const uint8_t *data; } job_t;
static void erase_piece(void *p) { flash_range_erase(((const job_t *)p)->at, PIECE); }
static void write_page(void *p) { flash_range_program(((const job_t *)p)->at, ((const job_t *)p)->data, FLASH_PAGE_SIZE); }
static uint8_t page[FLASH_PAGE_SIZE];      // always from memory: data that lies in the flash itself can't be read during the writing, the Pico hangs

static bool write_pages(uint32_t at, const uint8_t *data, uint32_t len) {
  for(uint32_t i = 0; i < len; i += FLASH_PAGE_SIZE) {
    memcpy(page, data + i, sizeof(page));
    job_t j = { at + i, page };
    if(flash_safe_execute(write_page, &j, 2000) != PICO_OK) return false;
  }
  return !memcmp(READ(at), data, len);
}

static bool blank(uint32_t at) {
  const uint32_t *p = (const uint32_t *)READ(at);
  for(uint32_t i = 0; i < PIECE / 4; i++) if(p[i] != 0xffffffff) return false;
  return true;
}

bool pico_half_erase(uint32_t len, bool *failed, void (*progress)(uint32_t, uint32_t)) {
  bool any = *failed = false;
  if(pico_half() < 0 || len > PICO_HALF_ROOM) *failed = true;
  for(uint32_t at = 0; !*failed && at < len; at += PIECE) {      // the first piece first: from then on it is no firmware
    job_t j = { start_of(true) + at, NULL };
    if(blank(j.at)) continue;
    any = true;
    *failed = flash_safe_execute(erase_piece, &j, 2000) != PICO_OK || !blank(j.at);
    if(!(at & 0xffff)) progress(at, len);
  }
  return any;
}

bool pico_half_write(uint32_t at, uint8_t *data) {
  int a, b;
  if(pico_half() < 0 || (at & (PIECE - 1)) || at >= PICO_HALF_ROOM) return false;
  if(!at) {
    uint32_t f = find(data, &a, &b);
    if(!f) return false;
    data[f + 1] |= TRIAL;
  }
  return write_pages(start_of(true) + at, data, PIECE);
}

bool pico_half_forget(void) {
  static const uint8_t nothing[1024];                         // find() looks for its marker in these; a bit can be made 0 without erasing
  return pico_half() >= 0 && write_pages(start_of(true), nothing, sizeof(nothing));
}

void pico_half_start(void) {
  if(pico_half() < 0) return;
  rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS, 100, XIP_BASE + start_of(true), 0);
}

bool pico_half_confirm(uint8_t *buf) {
  if(rom_explicit_buy(buf, PIECE)) return false;
  watchdog_disable();                                         // the trial's time limit
  return !pico_half_trial(false);
}

void pico_half_report(char *out, int size) {
  int a = 0, b = 0, n;
  if(!pico_half_version(false, &a, &b)) a = b = 0;
  if(pico_half() < 0) {
    snprintf(out, size, "pico: %d.%d, flash not divided\r\n", a, b);
    return;
  }
  n = snprintf(out, size, "pico: %d.%d in half %c%s", a, b, 'A' + pico_half(), pico_half_trial(false) ? ", on trial" : "");
  if(pico_half_version(true, &a, &b)) snprintf(out + n, size - n, "; %d.%d in the other%s\r\n", a, b, pico_half_trial(true) ? ", not confirmed" : "");
  else snprintf(out + n, size - n, "; the other is empty\r\n");
}

#else   // the Pico W's chip has no halves
int pico_half(void) { return -1; }
uint32_t pico_half_crc(bool other, uint32_t len) { return 0; }
bool pico_half_version(bool other, int *major, int *minor) { return false; }
bool pico_half_trial(bool other) { return false; }
bool pico_image_version(const uint8_t *first, int *major, int *minor) { return false; }
bool pico_half_erase(uint32_t len, bool *failed, void (*progress)(uint32_t, uint32_t)) { *failed = true; return false; }
bool pico_half_write(uint32_t at, uint8_t *data) { return false; }
bool pico_half_forget(void) { return false; }
void pico_half_start(void) { }
bool pico_half_confirm(uint8_t *buf) { return false; }
void pico_half_report(char *out, int size) { *out = 0; }
#endif
