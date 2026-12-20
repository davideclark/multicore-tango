/* acorn.c: which Acorn the multiboot chain runs (acorn-tango).
 *
 * The flash of the Tang holds four cores, each of which hands over to the next until the wanted one runs (0 BBC Micro,
 * 1 BBC Master, 2 Electron, 3 Atom). Both the core and this firmware start afresh at every step, so the choice is kept
 * in the Pico's own flash (there may be no SD card) and sent to every core before it leaves its reset.
 *
 * The flash sector just below BTstack's two (the Bluetooth pairings) is a small log: one page per change, the last
 * valid page counts. It is only erased when all its pages are used, as an erase stops everything else for about 50 ms. */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "task.h"
#include "pico/flash.h"
#include "pico/btstack_flash_bank.h"
#include "hardware/flash.h"

#include "../config.h"
#include "../debug.h"
#include "../mcu_hw.h"
#include "../spi.h"
#include "../sysctrl.h"
#include "acorn.h"

#define STORE_OFFSET (PICO_FLASH_BANK_STORAGE_OFFSET - FLASH_SECTOR_SIZE)
#define STORE_PAGES  (FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE)
#define STORE_MAGIC  0x314E5241u    /* "ARN1" */

typedef struct { uint32_t magic, machine, check; } record_t;

static const char *const names[4] = { "beeb", "master", "electron", "atom" };

extern char __flash_binary_end;

static const record_t *page(int n) {
  return (const record_t *)(XIP_BASE + STORE_OFFSET + n * FLASH_PAGE_SIZE);
}

static bool blank(int n) {
  const uint8_t *p = (const uint8_t *)page(n);
  for(unsigned i = 0; i < FLASH_PAGE_SIZE; i++) if(p[i] != 0xff) return false;
  return true;
}

// the saved machine, -1 = none
static int load(void) {
  for(int n = STORE_PAGES - 1; n >= 0; n--) {
    const record_t *r = page(n);
    if(r->magic == STORE_MAGIC && r->machine < 4 && r->check == ~(r->magic ^ r->machine)) return (int)r->machine;
  }
  return -1;
}

static uint8_t page_data[FLASH_PAGE_SIZE];
static int page_no;

static void write_page(void *erase) {
  if(erase) flash_range_erase(STORE_OFFSET, FLASH_SECTOR_SIZE);
  flash_range_program(STORE_OFFSET + page_no * FLASH_PAGE_SIZE, page_data, FLASH_PAGE_SIZE);
}

static bool save(int machine) {
  if(load() == machine) return true;
  if((uintptr_t)&__flash_binary_end - XIP_BASE > STORE_OFFSET) return false;   // never over the firmware

  // behind the last used page
  int n = STORE_PAGES;
  while(n > 0 && blank(n - 1)) n--;
  bool erase = n == STORE_PAGES;
  page_no = erase ? 0 : n;

  record_t r = { STORE_MAGIC, (uint32_t)machine, ~(STORE_MAGIC ^ (uint32_t)machine) };
  memset(page_data, 0xff, sizeof(page_data));
  memcpy(page_data, &r, sizeof(r));
  if(flash_safe_execute(write_page, erase ? (void *)1 : NULL, 1000) != PICO_OK) return false;
  return load() == machine;
}

int acorn_core(void) {
  return cfg && cfg->name && !strcmp(cfg->name, "Acorn");
}

// the menu's Machine entries (an action that sets 'M')
void acorn_choose(int machine) {
  if(acorn_core() && machine >= 0 && machine < 4 && !save(machine)) debugf("acorn: machine %d not saved", machine);
}

// the byte behind the status reply: 0xA0 + the core's number, + 8 for a test build that never hands over
static int running(void) {
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(SPI_TARGET_SYS);
  mcu_hw_spi_tx_u08(SPI_SYS_STATUS);
  unsigned char b = 0;
  for(int i = 0; i < 6; i++) b = mcu_hw_spi_tx_u08(0);
  mcu_hw_spi_end();
  return (b & 0xf0) == 0xa0 ? (b & 15) : -1;
}

void acorn_boot(void) {
  if(!acorn_core()) return;
  int m = load();
  debugf("acorn: saved machine %d, running %d", m, running());
  // nothing saved: the core that is running stays
  if(m >= 0) sys_set_val('M', m);
}

void acorn_machine_cmd(const char *arg, char *out, int size) {
  if(!acorn_core()) {
    snprintf(out, size, "ERROR: no acorn-tango core is running\r\n");
    return;
  }
  int r = running();
  if(!arg[0]) {
    int m = load();
    snprintf(out, size, "running: %s%s\r\nsaved: %s\r\n", r < 0 ? "unknown" : names[r & 3],
             r >= 0 && (r & 8) ? " slot (test build, does not switch)" : "", m < 0 ? "none" : names[m]);
    return;
  }
  int m = -1;
  for(int i = 0; i < 4; i++) if(!strcasecmp(arg, names[i])) m = i;
  if(m < 0) {
    snprintf(out, size, "usage: machine [beeb|master|electron|atom]\r\n");
    return;
  }
  if(!save(m)) {
    snprintf(out, size, "ERROR: not saved\r\n");
    return;
  }
  snprintf(out, size, r == m ? "OK: already running\r\n" : r >= 0 && (r & 8) ? "OK: saved, but this test build does not switch\r\n"
                                                         : "OK: switching\r\n");
}

// after the answer has gone out: the reset makes the core compare the choice with itself
void acorn_machine_switch(void) {
  int m = load(), r = running();
  if(!acorn_core() || m < 0 || r < 0 || r == m || (r & 8)) return;
  vTaskDelay(pdMS_TO_TICKS(200));
  sys_set_val('M', m);
  sys_run_action_by_name("reset");
}
