/* acorn.c: which Acorn the multiboot chain runs (acorn-tango).
 *
 * The flash of the Tang holds four cores, each of which hands over to the next until the wanted one runs (0 BBC Micro,
 * 1 BBC Master, 2 Electron, 3 Atom). Both the core and this firmware start afresh at every step, so the choice is kept
 * in the Pico's own flash (there may be no SD card) and sent to every core before it leaves its reset. The menu's
 * settings (co-processor, video, keyboard) are kept there too, saved as soon as they are changed.
 *
 * multicore-tango: a fifth machine, 4 = the Amiga, a NanoMig built with a hand-over (fpga/nanomig). It takes another
 * command to leave (see leave()) and the choice is saved here too.
 *
 * The flash sector just below BTstack's two (the Bluetooth pairings) is a small log: one page per change, the last
 * valid page counts. It is only erased when all its pages are used, as an erase stops everything else for about 50 ms. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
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
#include "../sdc.h"
#include "acorn.h"
#include "rescue.h"

#define STORE_OFFSET (PICO_FLASH_BANK_STORAGE_OFFSET - FLASH_SECTOR_SIZE)
#define STORE_PAGES  (FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE)
#define STORE_MAGIC1 0x314E5241u    /* "ARN1", firmware before the settings: magic, machine, check */
#define STORE_MAGIC2 0x324E5241u    /* "ARN2", firmware before the CMOS: the record without cmos_ok and cmos */
#define STORE_MAGIC  0x334E5241u    /* "ARN3" */
#define NO_MACHINE   0xff
#define AMIGA        4
#define C64          5          // C64Nano built with the same hand-over (fpga/c64)
#define A500         6          // NanoMig with the exact 68000 (docs/core-68000.md)
#define MACHINES     7
#define RESCUE       7          // not a machine: the rescue core, in the chain between the Atom and the Amiga
#define AMIGA_ID     0xb0       // its byte behind the status reply
#define C64_ID       0xb1
#define A500_ID      0xb2
#define HANDS_OVER(r) ((r) == AMIGA || (r) == C64 || (r) == A500)   // by 'G'; so does the rescue core
#define AMIGA_LEAVE  0xa5       // the only value of 'G' that makes it (and the C64) load the next core

#define HOP_TIMEOUT_MS 3000

#define CMOS_FIRST 14       // the Master's CMOS bytes 0-49 are RAM bytes 14-63 of its RTC (0-13: clock and registers)
#define CMOS_BYTES 50
#define CMOS_TARGET 0x41    // acorn_cmos.vhd

// the co-processor is kept per machine, the video mode belongs to the monitor
typedef struct {
  uint32_t magic;
  uint8_t machine;    // 0-6 or NO_MACHINE
  uint8_t dvi;        // the menu's 'H'
  uint8_t copro;      // the menu's 'C', bit n = machine n
  uint8_t keys;       // acorn_keys.c's settings
  uint8_t cmos_ok;    // 1: cmos holds the Master's CMOS RAM as it was last
  uint8_t cmos[CMOS_BYTES];
  uint8_t rescue;     // stay in the rescue core: 1 once, 2 an update is wanted, 3 one is being written (0 in older records);
                      // + 4 * the update installed last, 1-63 (a new field would make the records of older firmware invalid)
  uint32_t check;
} record_t;

static const char *const names[MACHINES] = { "beeb", "master", "electron", "atom", "amiga", "c64", "a500" };

extern char __flash_binary_end;

// by its real address: running from half B of the flash, XIP_BASE is where that half starts (docs/pico-updates.md)
#ifdef XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE
#define FLASH_READ_BASE XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE
#else
#define FLASH_READ_BASE XIP_BASE
#endif

static const record_t *page(int n) {
  return (const record_t *)(FLASH_READ_BASE + STORE_OFFSET + n * FLASH_PAGE_SIZE);
}

static bool blank(int n) {
  const uint8_t *p = (const uint8_t *)page(n);
  for(unsigned i = 0; i < FLASH_PAGE_SIZE; i++) if(p[i] != 0xff) return false;
  return true;
}

static uint32_t check2(uint32_t magic, const uint8_t *b) {
  return ~(magic ^ (b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24));
}

static uint32_t check(const record_t *r) {
  uint32_t h = check2(r->magic, &r->machine) ^ r->cmos_ok;
  for(int i = 0; i < CMOS_BYTES; i++) h = (h ^ r->cmos[i]) * 16777619u;
  return h;
}

// what was saved last; nothing yet = no machine and the menu's defaults
static record_t load(void) {
  record_t r;
  memset(&r, 0, sizeof(r));
  r.magic = STORE_MAGIC;
  r.machine = NO_MACHINE;
  for(int n = STORE_PAGES - 1; n >= 0; n--) {
    const record_t *p = page(n);
    if(p->magic == STORE_MAGIC && p->check == check(p) && (p->machine < MACHINES || p->machine == NO_MACHINE)) return *p;
    const uint32_t *old = (const uint32_t *)p;
    if(old[0] == STORE_MAGIC2 && old[2] == check2(old[0], &p->machine) && (p->machine < MACHINES || p->machine == NO_MACHINE)) {
      memcpy(&r.machine, &p->machine, 4);
      break;
    }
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
  return m < MACHINES ? m : -1;
}

static uint8_t page_data[FLASH_PAGE_SIZE];
static int page_no;

static void write_page(void *erase) {
  if(erase) flash_range_erase(STORE_OFFSET, FLASH_SECTOR_SIZE);
  flash_range_program(STORE_OFFSET + page_no * FLASH_PAGE_SIZE, page_data, FLASH_PAGE_SIZE);
}

// the last save had to erase first (every 16th does): USB devices are asleep then, see picohalf.h
static bool erased;
bool acorn_store_erased(void) { return erased; }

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
  erased = erase;

  memset(page_data, 0xff, sizeof(page_data));
  memcpy(page_data, &r, sizeof(r));
  if(flash_safe_execute(write_page, erase ? (void *)1 : NULL, 1000) != PICO_OK) return false;
  now = load();
  return !memcmp(&now, &r, sizeof(r));
}

/* At the start, before USB runs: if many pages are used, erase now and keep the last record, so that no save has to erase later (it would put
 * the USB devices to sleep). */
void acorn_store_tidy(void) {
  int n = 0;
  while(n < STORE_PAGES && !blank(n)) n++;
  if(n < STORE_PAGES / 2 || (uintptr_t)&__flash_binary_end - XIP_BASE > STORE_OFFSET) return;
  record_t r = load();
  memset(page_data, 0xff, sizeof(page_data));
  memcpy(page_data, &r, sizeof(r));
  page_no = 0;
  flash_safe_execute(write_page, (void *)1, 1000);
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
  if(acorn_core() && machine >= 0 && machine < MACHINES && !save_machine(machine)) debugf("acorn: machine %d not saved", machine);
}

// the byte behind the status reply, or -1 without a valid reply (noise while a core is being loaded)
static int status_id(void) {
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(SPI_TARGET_SYS);
  mcu_hw_spi_tx_u08(SPI_SYS_STATUS);
  unsigned char b[6];
  for(int i = 0; i < 6; i++) b[i] = mcu_hw_spi_tx_u08(0);
  mcu_hw_spi_end();
  return b[1] == 0x5c && b[2] == 0x42 ? b[5] : -1;
}

// it is 0xA0 + the core's number, + 8 for a test build that never hands over; NanoMig sends 0 there
static int running(void) {
  int id = status_id();
  return id >= 0 && (id & 0xf0) == 0xa0 ? (id & 15) : -1;
}

// the same, and AMIGA for the Amiga core that can hand over (not for the original NanoMig: -1)
static int running_any(void) {
  int id = status_id();
  if(id == AMIGA_ID) return AMIGA;
  if(id == C64_ID) return C64;
  if(id == A500_ID) return A500;
  if(id == RESCUE_ID) return RESCUE;
  return id >= 0 && (id & 0xf0) == 0xa0 ? (id & 15) : -1;
}

// make core r load the next one in the flash
static void leave(int r, int want) {
  if(HANDS_OVER(r) || r == RESCUE) {
    sys_set_val('G', AMIGA_LEAVE);
    return;
  }
  // an Acorn goes when the number isn't its own; it only looks at two bits, so for the Amiga send any other Acorn's
  sys_set_val('M', want < 4 ? want : (r + 1) & 3);
  vTaskDelay(pdMS_TO_TICKS(5));
  sys_set_val('R', 0);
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

bool acorn_c64(void) {
  return status_id() == C64_ID;
}

bool acorn_a500(void) {
  return status_id() == A500_ID;
}

int acorn_present(void) {
  return running() >= 0;
}

/* The same answer without asking the FPGA again: sdc.c needs it for every sector, on an Amiga core too. Asked once, when
 * acorn_hop() has reached the core that stays; another core restarts the Pico, so it can't go stale. Without a valid
 * reply then it stays unknown, and each call asks. */
static int known = -1;

void acorn_remember_core(void) {
  int id = status_id();
  if(id >= 0) known = (id & 0xf0) == 0xa0;
}

int acorn_present_cached(void) {
  return known >= 0 ? known : acorn_present();
}

// Right after the start, before anything else: step through the chain to the saved machine. Each core holds its reset
// until it is released here and then either stays or loads the next one. Going through this firmware's whole start at
// every step (a new core restarts the Pico) took about 3 s a step.
static int hops;

int acorn_rescue_flag(void) {
  return load().rescue & 3;
}

bool acorn_rescue_set(int on) {
  record_t r = load();
  r.rescue = (uint8_t)((r.rescue & ~3) | on);
  return save(r);
}

// the update is finished: no flag any more, and its number
bool acorn_update_done(int release) {
  record_t r = load();
  r.rescue = (uint8_t)(release * 4);                        // update.c takes no number above 63
  return save(r);
}

int acorn_update_installed(void) {
  return load().rescue >> 2;
}

void acorn_hop(void) {
  int want = load_machine(), first = -1;
  int flag = acorn_rescue_flag();
  bool rescue = flag > 0;
  for(hops = 0; hops < 2 * (MACHINES + 1); hops++) {
    int r = running_any();
    if(r == RESCUE && rescue) {
      if(flag == 1) acorn_rescue_set(0);         // once: the next power-on goes to the machines again
      if(rescue_enter()) return;
      acorn_trace("the rescue core does not stay");
      rescue = false;
    }
    if(r < 0 || r >= 8 || (r != RESCUE && !rescue && (want < 0 || r == want))) return;   // there, or a core that never hands over
    if(r == first) {
      if(!rescue) {
        acorn_trace("%s is not in the flash", want < 0 ? "a machine" : names[want]);     // once round: stay here
        return;
      }
      acorn_trace("no rescue core in the chain");
      if(flag < 3) acorn_rescue_set(0);
      rescue = false;
      if(want < 0 || r == want) return;
    }
    if(first < 0 && r != RESCUE) first = r;      // the rescue core goes on by itself: never stop there
    leave(r, want < 0 || rescue ? (r + 1) & 3 : want);
    // the next core is there within about a quarter of a second
    int wait = HOP_TIMEOUT_MS / 10, now;
    do {
      vTaskDelay(pdMS_TO_TICKS(10));
      now = running_any();
    } while((now < 0 || now == r) && --wait);
    if(now < 0 || now == r) {
      debugf("acorn: core %d did not hand over", r);
      return;      // the normal start deals with whatever runs
    }
  }
}

static unsigned start_ms;    // from the Pico's start to the machine's, for the "machine" command

/* ---------------- the Master's CMOS RAM (the shield has no battery-backed one) ----------------
 * acorn_cmos.vhd keeps a copy of the core's RTC/CMOS RAM and marks the bytes the 6502 changed. At the start, with the
 * machine still in its reset, the saved bytes are written back; then a task asks for changes once a second and saves the
 * CMOS bytes 2 s after the last change (a *CONFIGURE is often several). The core then sets the co-processor bits from
 * the menu at the end of the reset (patch_top.py's patch_rtc). */
static TaskHandle_t cmos_task_handle;
static int cmos_saves, cmos_fails;

static bool cmos_id(void) {
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(CMOS_TARGET);
  mcu_hw_spi_tx_u08(0);
  uint8_t a = mcu_hw_spi_tx_u08(0), b = mcu_hw_spi_tx_u08(0);
  mcu_hw_spi_end();
  return a == 'C' && b == 64;
}

// the changed bytes (bit n = RAM byte n) and the whole RAM as the FPGA sees it
static uint64_t cmos_read(uint8_t ram[64]) {
  uint8_t b[72];
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(CMOS_TARGET);
  mcu_hw_spi_tx_u08(1);
  for(int i = 0; i < 72; i++) b[i] = mcu_hw_spi_tx_u08(0);
  mcu_hw_spi_end();
  uint64_t mask = 0;
  for(int i = 7; i >= 0; i--) mask = mask << 8 | b[i];
  memcpy(ram, b + 8, 64);
  return mask;
}

static void cmos_write(const uint8_t *cmos) {
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(CMOS_TARGET);
  mcu_hw_spi_tx_u08(2);
  for(int i = 0; i < CMOS_BYTES; i++) {
    mcu_hw_spi_tx_u08((uint8_t)(CMOS_FIRST + i));
    mcu_hw_spi_tx_u08(cmos[i]);
  }
  mcu_hw_spi_end();
}

static uint8_t bcd(int v) { return (uint8_t)((v / 10) << 4 | (v % 10)); }

/* The clock: the core's RTC doesn't run (with the Dock, upstream's cmos_rtc_bridge copies the time from its battery-backed
 * PCF8583 all the time). Here the Pico writes the network time (local, with config.ini's [NTP] TIMEZONE and DST) into
 * the 146818's registers once a second, in BCD as the core's defaults are: 0 seconds, 2 minutes, 4 hours, 6 day of week
 * (1 = Sunday), 7 date, 8 month, 9 year. Written as the Pico's, so they are no change to save. */
bool mcu_hw_local_time(time_t *t);     /* mcu_hw.c: from SNTP, false until it is known */
static bool clock_set;

static void cmos_clock(void) {
  time_t t;
  if(!mcu_hw_local_time(&t)) return;
  struct tm tm;
  gmtime_r(&t, &tm);              // already local time
  const uint8_t reg[7] = { 0, 2, 4, 6, 7, 8, 9 };
  const uint8_t val[7] = { bcd(tm.tm_sec), bcd(tm.tm_min), bcd(tm.tm_hour), (uint8_t)(tm.tm_wday + 1), bcd(tm.tm_mday),
                           bcd(tm.tm_mon + 1), bcd(tm.tm_year % 100) };
  mcu_hw_spi_begin();
  mcu_hw_spi_tx_u08(CMOS_TARGET);
  mcu_hw_spi_tx_u08(2);
  for(int i = 0; i < 7; i++) {
    mcu_hw_spi_tx_u08(reg[i]);
    mcu_hw_spi_tx_u08(val[i]);
  }
  mcu_hw_spi_end();
  if(!clock_set) acorn_trace("clock set: %04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                             tm.tm_hour, tm.tm_min, tm.tm_sec);
  clock_set = true;
}

static void cmos_task(void *p) {
  (void)p;
  uint8_t ram[64];
  TickType_t changed = 0;
  bool pending = false;
  for(;;) {
    vTaskDelay(pdMS_TO_TICKS(clock_set ? 1000 : 250));   // the first time as soon as the network has it
    cmos_clock();
    uint64_t mask = cmos_read(ram);
    if(mask >> CMOS_FIRST) {
      changed = xTaskGetTickCount();
      pending = true;
    }
    if(pending && xTaskGetTickCount() - changed >= pdMS_TO_TICKS(2000)) {
      pending = false;
      record_t s = load();
      s.cmos_ok = 1;
      memcpy(s.cmos, ram + CMOS_FIRST, CMOS_BYTES);
      if(save(s)) cmos_saves++;
      else cmos_fails++;
      acorn_trace("cmos saved");
    }
  }
}

static void cmos_start(const record_t *s) {
  if(!cmos_id()) {
    acorn_trace("no cmos target in this core");
    return;
  }
  if(s->cmos_ok) {
    cmos_write(s->cmos);
    uint8_t ram[64];
    vTaskDelay(pdMS_TO_TICKS(2));
    cmos_read(ram);            // also clears anything marked before
    acorn_trace(memcmp(ram + CMOS_FIRST, s->cmos, CMOS_BYTES) ? "cmos restore FAILED" : "cmos restored");
  }
  if(!cmos_task_handle) xTaskCreate(cmos_task, "acorn_cmos", 512, NULL, 1, &cmos_task_handle);
}

// "machine cmos [forget]"
static void cmos_cmd(const char *arg, char *out, int size) {
  record_t s = load();
  if(!strcasecmp(arg, "forget")) {
    s.cmos_ok = 0;
    memset(s.cmos, 0, sizeof(s.cmos));
    snprintf(out, size, save(s) ? "OK: forgotten (the core's defaults after the next power-on)\r\n" : "ERROR: not saved\r\n");
    return;
  }
  int len = snprintf(out, size, "saved: %s, %d saves this start%s\r\nclock: %s\r\n", s.cmos_ok ? "yes" : "no", cmos_saves,
                     cmos_fails ? ", some FAILED" : "", clock_set ? "set from the network" : "not set (no network time yet)");
  for(int i = 0; s.cmos_ok && i < CMOS_BYTES && len < size - 8; i++)
    len += snprintf(out + len, size - len, "%02x%s", s.cmos[i], i % 16 == 15 ? "\r\n" : " ");
  if(len < size - 3) snprintf(out + len, size - len, "\r\n");
}

void acorn_boot(void) {
  if(!acorn_core()) return;
  record_t s = load();
  int r = running();
  debugf("acorn: saved machine %d, running %d, copro %x, dvi %d", s.machine, r, s.copro, s.dvi);
  // acorn_hop() has done what it could: the core that is running stays (with another number it would hand over at the
  // end of its reset, for ever if the saved machine isn't in the flash)
  if(r >= 0 && r < 4) sys_set_val('M', r);
  else if(r < 0 && s.machine < 4) sys_set_val('M', s.machine);
  if(r >= 0) menu_set_value('C', s.copro >> (r & 3) & 1);
  acorn_keys_init(r < 0 ? 0 : r);
  menu_set_value('H', s.dvi & 1);
  // the Master, or a test build (its number is 0 whatever it is: the CMOS target answers only in the Beeb's or Master's)
  if(r >= 0 && ((r & 3) == 1 || (r & 8))) cmos_start(&s);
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
  if(!strncasecmp(arg, "cmos", 4) && (!arg[4] || arg[4] == ' ')) {
    cmos_cmd(arg[4] ? arg + 5 : "", out, size);
    return;
  }
  if(!strcasecmp(arg, "trace")) {
    snprintf(out, size, "%s", trace_buf[0] ? trace_buf : "(nothing)\r\n");
    return;
  }
  int r = running_any();
  if(!acorn_core() && !HANDS_OVER(r) && r != RESCUE) {
    snprintf(out, size, "ERROR: no acorn-tango core is running\r\n%s", trace_buf);
    return;
  }
  if(!arg[0]) {
    int m = load_machine();
    if(HANDS_OVER(r) || r == RESCUE) {
      snprintf(out, size, "running: %s\r\nsaved: %s\r\n%d steps\r\n", r == RESCUE ? "rescue" : names[r], m < 0 ? "none" : names[m], hops);
      return;
    }
    snprintf(out, size, "running: %s%s\r\nsaved: %s\r\nstarted after %u ms, %d steps\r\n", r < 0 ? "unknown" : names[r & 3],
             r >= 0 && (r & 8) ? " slot (test build, does not switch)" : "", m < 0 ? "none" : names[m], start_ms, hops);
    int len = (int)strlen(out);
    acorn_card_report(out + len, size - len);
    return;
  }
  int m = -1;
  for(int i = 0; i < MACHINES; i++) if(!strcasecmp(arg, names[i])) m = i;
  if(m < 0) {
    snprintf(out, size, "usage: machine [beeb|master|electron|atom|amiga|c64|trace|cmos [forget]]\r\n");
    return;
  }
  if(!save_machine(m)) {
    snprintf(out, size, "ERROR: not saved\r\n");
    return;
  }
  snprintf(out, size, r == m ? "OK: already running\r\n" : r >= 8 ? "OK: saved, but this test build does not switch\r\n"
                                                         : "OK: switching\r\n");
}

/* The Amiga (and the C64) writes to its disk images on the card at any time. So stop it, let the sector it is writing finish, and keep
 * everything of ours (FTP, the title list) off the card too until the next core is there; then start afresh. */
static void leave_amiga(int r) {
  sys_set_val('R', 1);
  vTaskDelay(pdMS_TO_TICKS(500));
  sdc_lock();
  vTaskDelay(pdMS_TO_TICKS(50));
  leave(r, 0);              // to the next core
  int wait = HOP_TIMEOUT_MS / 10, now;
  do {
    vTaskDelay(pdMS_TO_TICKS(10));
    now = running_any();
  } while((now < 0 || now == r) && --wait);
  if(now >= 0 && now != r) mcu_hw_reset();
  sdc_unlock();
  if(r == C64) sys_set_val('G', 0);         // there it is also "Pause OSD"
  sys_set_val('R', 0);
  acorn_trace("%s did not hand over", names[r]);
}

// leave the rescue core for the first machine; this firmware starts afresh and goes on to the saved one
static void leave_rescue(void) {
  leave(RESCUE, 0);
  int wait = HOP_TIMEOUT_MS / 10, now;
  do {
    vTaskDelay(pdMS_TO_TICKS(10));
    now = running_any();
  } while((now < 0 || now == RESCUE) && --wait);
  mcu_hw_reset();
}

// after the answer has gone out: the reset makes an Acorn compare the choice with itself
void acorn_machine_switch(void) {
  int m = load_machine(), r = running_any();
  bool rescue = acorn_rescue_flag() > 0;
  if(r < 0 || r >= 8 || (!rescue && r != RESCUE && (m < 0 || r == m))) return;
  vTaskDelay(pdMS_TO_TICKS(200));
  if(r == RESCUE) {
    leave_rescue();
    return;
  }
  if(HANDS_OVER(r)) {
    leave_amiga(r);
    return;
  }
  if(!acorn_core()) return;
  sys_set_val('M', m >= 0 && m < 4 && m != r ? m : (r + 1) & 3);
  sys_run_action_by_name("reset");
}

// "rescue start": to the rescue core, which stays; "rescue end": back to the machine. True: call acorn_machine_switch() when the answer is out
bool acorn_rescue_cmd(const char *arg, char *out, int size) {
  int r = running_any();
  if(!strcasecmp(arg, "start")) {
    if(r == RESCUE) snprintf(out, size, "OK: already running\r\n");
    else if(r < 0 || r >= 8 || (r < 4 && !acorn_core())) snprintf(out, size, "ERROR: this core does not switch\r\n");
    else if(!acorn_rescue_set(1)) snprintf(out, size, "ERROR: not saved\r\n");
    else {
      snprintf(out, size, "OK: switching\r\n");
      return true;
    }
  } else if(!strcasecmp(arg, "end")) {
    if(update_busy()) {
      snprintf(out, size, "ERROR: an update is being written\r\n");
      return false;
    }
    acorn_rescue_set(0);
    snprintf(out, size, r == RESCUE ? "OK: switching\r\n" : "OK: not running\r\n");
    return r == RESCUE;
  } else {
    snprintf(out, size, "rescue core: %s\r\nusage: rescue start|end\r\n", r == RESCUE ? "running" : "not running");
  }
  return false;
}

/* ---------------- the menu's Machine page, the same on every machine ----------------
 * The Acorn cores bring one without the Amiga, the Amiga core none, so it is made here and no core has to be rebuilt.
 * Only on cores that can hand over: the original NanoMig gets no page. */
static int menu_machine = -1;       // the machine that runs; another one restarts the Pico, so it can't go stale
static volatile bool switching;

// a task of its own: leaving the Amiga waits for the card, and the menu task must not
static void switch_task(void *p) {
  int m = (int)(intptr_t)p;
  if(m < 0 || save_machine(m)) acorn_machine_switch();      // -1: to the rescue core, for an update
  else acorn_trace("machine %d not saved", m);
  switching = false;
  vTaskDelete(NULL);
}

static void menu_switch(int m) {
  if(switching || m == menu_machine) return;
  switching = true;
  if(xTaskCreate(switch_task, "machine", 1024, (void *)(intptr_t)m, 2, NULL) != pdPASS) switching = false;
}

static void to_beeb(void)     { menu_switch(0); }
static void to_master(void)   { menu_switch(1); }
static void to_electron(void) { menu_switch(2); }
static void to_atom(void)     { menu_switch(3); }
static void to_amiga(void)    { menu_switch(AMIGA); }
static void to_c64(void)      { menu_switch(C64); }
static void to_a500(void)     { menu_switch(A500); }

// in the order shown
static const struct { const char *label; void (*go)(void); int machine; } choices[MACHINES] = {
  { "Amiga", to_amiga, AMIGA }, { "Amiga 500 (68000)", to_a500, A500 }, { "BBC Micro", to_beeb, 0 }, { "BBC Master", to_master, 1 },
  { "Electron", to_electron, 2 }, { "Atom", to_atom, 3 }, { "C64", to_c64, C64 }
};

/* the last line of the first page: names the update on the USB stick and starts it (update.c) */
static int update_release;          // 0: none
static char update_label[28];

static void update_no_stick(void) {
  int n = acorn_update_installed();
  update_release = 0;
  if(n) snprintf(update_label, sizeof(update_label), "Update %d is installed", n);
  else snprintf(update_label, sizeof(update_label), "No update on USB");
}

const char *acorn_update_stick(bool in) {
  static char msg[110];
  char text[81];
  const char *wrong = in ? update_look(&update_release, text) : "";
  if(wrong) {
    update_no_stick();
    return NULL;
  }
  if(acorn_update_installed() == update_release) {              // still in the socket: don't offer it again, but a press does it
    snprintf(update_label, sizeof(update_label), "Update %d is installed", update_release);
    return NULL;
  }
  snprintf(update_label, sizeof(update_label), "Start update %d", update_release);
  snprintf(msg, sizeof(msg), "%s\nTo start it, see the menu", text);
  return msg;
}

static void update_start(void) {
  char cmd[24], out[100], text[81];
  const char *wrong = NULL;
  if(switching) return;
  if(!update_release) {                                     // look again, and say why not
    int release;
    wrong = update_look(&release, text);
    if(!wrong) {                                            // a good one after all: its name first
      acorn_update_stick(true);
      return;
    }
  } else {
    snprintf(cmd, sizeof(cmd), "start %d", update_release);
    if(!update_cmd(cmd, out, sizeof(out))) {                // another stick, or none any more
      out[strcspn(out, "\r\n")] = 0;
      wrong = out;
    } else {
      switching = true;
      if(xTaskCreate(switch_task, "machine", 1024, (void *)(intptr_t)-1, 2, NULL) != pdPASS) {
        switching = false;
        acorn_rescue_set(0);
        wrong = "not started: no memory";
      }
    }
  }
  if(wrong) menu_draw_dialog_for("Update", wrong, pdMS_TO_TICKS(6000));
  else osd_enable(OSD_INVISIBLE);
}

static void update_menu_add(void) {
  static config_action_command_t go;
  static config_action_t action;
  static config_button_t button;
  static config_menu_entry_t entry;
  go.code = CONFIG_ACTION_COMMAND_EXEC;
  go.exec = update_start;
  if(!update_release) update_no_stick();
  action.name = (char *)"update";
  action.commands = &go;
  button.label = update_label;
  button.action = &action;
  entry.type = CONFIG_MENU_ENTRY_BUTTON;
  entry.button = &button;
  config_menu_entry_t **at = &cfg->menu->entries;
  while(*at) at = &(*at)->next;
  *at = &entry;
}

// once, after the core's menu has been read
void acorn_menu_add(void) {
  static config_action_command_t hide[MACHINES], go[MACHINES];
  static config_action_t actions[MACHINES];
  static config_button_t buttons[MACHINES];
  static config_menu_entry_t entries[MACHINES], page_entry;
  static config_menu_t page_menu;

  int r = running_any();
  if(!cfg || !cfg->menu || r < 0 || r >= 8) return;
  menu_machine = r;
  update_menu_add();

  for(int i = 0; i < MACHINES; i++) {
    hide[i].code = CONFIG_ACTION_COMMAND_HIDE;
    hide[i].next = &go[i];
    go[i].code = CONFIG_ACTION_COMMAND_EXEC;
    go[i].exec = choices[i].go;
    actions[i].name = (char *)names[choices[i].machine];
    actions[i].commands = &hide[i];
    buttons[i].label = (char *)choices[i].label;
    buttons[i].action = &actions[i];
    entries[i].type = CONFIG_MENU_ENTRY_BUTTON;
    entries[i].button = &buttons[i];
    entries[i].next = i + 1 < MACHINES ? &entries[i + 1] : NULL;
  }

  // the core's own page (Acorn): new contents
  config_menu_entry_t **at = &cfg->menu->entries;
  for(config_menu_entry_t *e = *at; e; e = e->next)
    if(e->type == CONFIG_MENU_ENTRY_MENU && e->menu->label && !strcmp(e->menu->label, "Machine")) {
      e->menu->entries = entries;
      return;
    }

  // none (Amiga, C64): before the first page, so behind the floppy and the config
  while(*at && (*at)->type != CONFIG_MENU_ENTRY_MENU) at = &(*at)->next;
  page_menu.label = (char *)"Machine";
  page_menu.entries = entries;
  page_entry.type = CONFIG_MENU_ENTRY_MENU;
  page_entry.menu = &page_menu;
  page_entry.next = *at;
  *at = &page_entry;
}

// this button is the machine that runs
bool acorn_menu_running(const config_button_t *button) {
  if(menu_machine < 0 || !button->action || !button->action->commands) return false;
  const config_action_command_t *c = button->action->commands->next;
  if(!c || c->code != CONFIG_ACTION_COMMAND_EXEC) return false;
  for(int i = 0; i < MACHINES; i++) if(choices[i].go == c->exec) return choices[i].machine == menu_machine;
  return false;
}
