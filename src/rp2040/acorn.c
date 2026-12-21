/* acorn.c: which Acorn the multiboot chain runs (acorn-tango).
 *
 * The flash of the Tang holds four cores, each of which hands over to the next until the wanted one runs (0 BBC Micro,
 * 1 BBC Master, 2 Electron, 3 Atom). Both the core and this firmware start afresh at every step, so the choice is kept
 * in the Pico's own flash (there may be no SD card) and sent to every core before it leaves its reset. The menu's
 * settings (co-processor, video, keyboard) are kept there too, saved as soon as they are changed.
 *
 * The flash sector just below BTstack's two (the Bluetooth pairings) is a small log: one page per change, the last
 * valid page counts. It is only erased when all its pages are used, as an erase stops everything else for about 50 ms. */
#include <stdarg.h>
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
#include "../menu.h"
#include "../spi.h"
#include "../sysctrl.h"
#include "acorn.h"

#define STORE_OFFSET (PICO_FLASH_BANK_STORAGE_OFFSET - FLASH_SECTOR_SIZE)
#define STORE_PAGES  (FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE)
#define STORE_MAGIC1 0x314E5241u    /* "ARN1", firmware before the settings: magic, machine, check */
#define STORE_MAGIC  0x324E5241u    /* "ARN2" */
#define NO_MACHINE   0xff

#define HOP_TIMEOUT_MS 3000

// the co-processor is kept per machine, the video mode belongs to the monitor
typedef struct {
  uint32_t magic;
  uint8_t machine;    // 0-3 or NO_MACHINE
  uint8_t dvi;        // the menu's 'H'
  uint8_t copro;      // the menu's 'C', bit n = machine n
  uint8_t keys;       // acorn_keys.c's settings
  uint32_t check;
} record_t;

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

static uint32_t check(const record_t *r) {
  return ~(r->magic ^ (r->machine | r->dvi << 8 | r->copro << 16 | (uint32_t)r->keys << 24));
}

// what was saved last; nothing yet = no machine and the menu's defaults
static record_t load(void) {
  record_t r = { STORE_MAGIC, NO_MACHINE, 0, 0, 0, 0 };
  for(int n = STORE_PAGES - 1; n >= 0; n--) {
    const record_t *p = page(n);
    if(p->magic == STORE_MAGIC && p->check == check(p) && (p->machine < 4 || p->machine == NO_MACHINE)) return *p;
    const uint32_t *old = (const uint32_t *)p;
    if(old[0] == STORE_MAGIC1 && old[1] < 4 && old[2] == ~(old[0] ^ old[1])) {
      r.machine = (uint8_t)old[1];
      break;
    }
  }
  r.check = check(&r);
  return r;
}

static int load_machine(void) {
  uint8_t m = load().machine;
  return m < 4 ? m : -1;
}

static uint8_t page_data[FLASH_PAGE_SIZE];
static int page_no;

static void write_page(void *erase) {
  if(erase) flash_range_erase(STORE_OFFSET, FLASH_SECTOR_SIZE);
  flash_range_program(STORE_OFFSET + page_no * FLASH_PAGE_SIZE, page_data, FLASH_PAGE_SIZE);
}

static bool save(record_t r) {
  r.check = check(&r);
  record_t now = load();
  if(!memcmp(&now, &r, sizeof(r))) return true;
  if((uintptr_t)&__flash_binary_end - XIP_BASE > STORE_OFFSET) return false;   // never over the firmware

  // behind the last used page
  int n = STORE_PAGES;
  while(n > 0 && blank(n - 1)) n--;
  bool erase = n == STORE_PAGES;
  page_no = erase ? 0 : n;

  memset(page_data, 0xff, sizeof(page_data));
  memcpy(page_data, &r, sizeof(r));
  if(flash_safe_execute(write_page, erase ? (void *)1 : NULL, 1000) != PICO_OK) return false;
  now = load();
  return !memcmp(&now, &r, sizeof(r));
}

static bool save_machine(int machine) {
  record_t r = load();
  r.machine = (uint8_t)machine;
  return save(r);
}

int acorn_core(void) {
  return cfg && cfg->name && !strcmp(cfg->name, "Acorn");
}

// the menu's Machine entries (an action that sets 'M')
void acorn_choose(int machine) {
  if(acorn_core() && machine >= 0 && machine < 4 && !save_machine(machine)) debugf("acorn: machine %d not saved", machine);
}

// the byte behind the status reply: 0xA0 + the core's number, + 8 for a test build that never hands over
static int running(void) {
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(SPI_TARGET_SYS);
  mcu_hw_spi_tx_u08(SPI_SYS_STATUS);
  unsigned char b[6];
  for(int i = 0; i < 6; i++) b[i] = mcu_hw_spi_tx_u08(0);
  mcu_hw_spi_end();
  // the first bytes are the status reply itself: anything else is noise while a core is being loaded
  return b[1] == 0x5c && b[2] == 0x42 && (b[5] & 0xf0) == 0xa0 ? (b[5] & 15) : -1;
}

/* After a power-on the FPGA answers before its clock has settled: the Beeb's and Master's bridge runs on a PLL fed by the
 * board's clock chip, which the Tang's BL616 sets up at that time. For about 200 ms the replies have wrong bits (seen:
 * "00 5c 5c 40 00 00", then right from 562 ms: "00 5c 42 00 00 a0"), and a menu read then fails: no menu, no Options.
 * So wait until the status reply is the same five times in a row (20 ms apart), at most 3 s. Any core passes this. */
void acorn_status_settle(void) {
  unsigned char last[6] = { 0 };
  int same = 0, changes = 0;
  TickType_t t0 = xTaskGetTickCount();
  while(same < 5 && xTaskGetTickCount() - t0 < pdMS_TO_TICKS(3000)) {
    mcu_hw_spi_begin();
    mcu_hw_spi_tx_u08(SPI_TARGET_SYS);
    mcu_hw_spi_tx_u08(SPI_SYS_STATUS);
    unsigned char b[6];
    for(int i = 0; i < 6; i++) b[i] = mcu_hw_spi_tx_u08(0);
    mcu_hw_spi_end();
    if(!memcmp(b, last, 6) && b[1] == 0x5c && b[2] == 0x42) {
      same++;
    } else {
      if(same || changes == 0) acorn_trace("status %02x %02x %02x %02x %02x %02x", b[0], b[1], b[2], b[3], b[4], b[5]);
      memcpy(last, b, 6);
      same = 0;
      changes++;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  acorn_trace("status settled after %d changes: %02x", changes, last[5]);
}

int acorn_machine(void) {
  int r = running();
  return r < 0 ? -1 : (r & 3);
}

int acorn_present(void) {
  return running() >= 0;
}

// Right after the start, before anything else: step through the chain to the saved machine. Each core holds its reset
// until it is released here and then either stays or loads the next one. Going through this firmware's whole start at
// every step (a new core restarts the Pico) took about 3 s a step.
static int hops;

void acorn_hop(void) {
  int want = load_machine();
  if(want < 0) return;
  for(hops = 0; hops < 4; hops++) {
    int r = running();
    if(r < 0 || r == want || (r & 8)) return;
    sys_set_val('M', want);
    vTaskDelay(pdMS_TO_TICKS(5));
    sys_set_val('R', 0);
    // the next core is there within about a quarter of a second
    int wait = HOP_TIMEOUT_MS / 10, now;
    do {
      vTaskDelay(pdMS_TO_TICKS(10));
      now = running();
    } while((now < 0 || now == r) && --wait);
    if(now < 0 || now == r) {
      debugf("acorn: core %d did not hand over", r);
      return;      // the normal start deals with whatever runs
    }
  }
}

static unsigned start_ms;    // from the Pico's start to the machine's, for the "machine" command

void acorn_boot(void) {
  if(!acorn_core()) return;
  record_t s = load();
  int r = running();
  debugf("acorn: saved machine %d, running %d, copro %x, dvi %d", s.machine, r, s.copro, s.dvi);
  // nothing saved: the core that is running stays
  if(s.machine < 4) sys_set_val('M', s.machine);
  if(r >= 0) menu_set_value('C', s.copro >> (r & 3) & 1);
  acorn_keys_init(r < 0 ? 0 : r);
  menu_set_value('H', s.dvi & 1);
  start_ms = (unsigned)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

uint8_t acorn_keys_get(void) {
  return load().keys;
}

bool acorn_keys_set(uint8_t v) {
  record_t s = load();
  s.keys = v;
  return save(s);
}

// the menu's settings as they are now, for the machine that is running; 0 = saved
int acorn_save_settings(void) {
  record_t s = load();
  int r = running(), k = -1, u = -1;
  for(const menu_variable_t *v = menu_get_variables(); v; v = v->next) {
    if(v->id == 'H') s.dvi = v->value != 0;
    if(v->id == 'K') k = v->value;
    if(v->id == 'U') u = v->value;
    if(v->id == 'C' && r >= 0) {
      s.copro &= (uint8_t)~(1 << (r & 3));
      if(v->value) s.copro |= (uint8_t)(1 << (r & 3));
    }
  }
  // the keyboard's two (a menu without them, from an older core, leaves them as they are)
  if(k >= 0 && u >= 0) s.keys = acorn_keys_from_menu(k, u);
  return save(s) ? 0 : -1;
}

static char trace_buf[400];

void acorn_trace(const char *fmt, ...) {
  size_t len = strlen(trace_buf);
  if(len >= sizeof(trace_buf) - 8) return;
  len += (size_t)snprintf(trace_buf + len, sizeof(trace_buf) - len, "%u ms: ",
                          (unsigned)(xTaskGetTickCount() * portTICK_PERIOD_MS));
  va_list ap;
  va_start(ap, fmt);
  if(len < sizeof(trace_buf)) len += (size_t)vsnprintf(trace_buf + len, sizeof(trace_buf) - len, fmt, ap);
  va_end(ap);
  if(len < sizeof(trace_buf) - 3) strcat(trace_buf, "\r\n");
}

void acorn_machine_cmd(const char *arg, char *out, int size) {
  if(!strcasecmp(arg, "trace")) {
    snprintf(out, size, "%s", trace_buf[0] ? trace_buf : "(nothing)\r\n");
    return;
  }
  if(!acorn_core()) {
    snprintf(out, size, "ERROR: no acorn-tango core is running\r\n%s", trace_buf);
    return;
  }
  int r = running();
  if(!arg[0]) {
    int m = load_machine();
    snprintf(out, size, "running: %s%s\r\nsaved: %s\r\nstarted after %u ms, %d steps\r\n", r < 0 ? "unknown" : names[r & 3],
             r >= 0 && (r & 8) ? " slot (test build, does not switch)" : "", m < 0 ? "none" : names[m], start_ms, hops);
    int len = (int)strlen(out);
    acorn_card_report(out + len, size - len);
    return;
  }
  int m = -1;
  for(int i = 0; i < 4; i++) if(!strcasecmp(arg, names[i])) m = i;
  if(m < 0) {
    snprintf(out, size, "usage: machine [beeb|master|electron|atom]\r\n");
    return;
  }
  if(!save_machine(m)) {
    snprintf(out, size, "ERROR: not saved\r\n");
    return;
  }
  snprintf(out, size, r == m ? "OK: already running\r\n" : r >= 0 && (r & 8) ? "OK: saved, but this test build does not switch\r\n"
                                                         : "OK: switching\r\n");
}

// after the answer has gone out: the reset makes the core compare the choice with itself
void acorn_machine_switch(void) {
  int m = load_machine(), r = running();
  if(!acorn_core() || m < 0 || r < 0 || r == m || (r & 8)) return;
  vTaskDelay(pdMS_TO_TICKS(200));
  sys_set_val('M', m);
  sys_run_action_by_name("reset");
}
