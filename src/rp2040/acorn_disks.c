/* acorn_disks.c: the SD card and BEEB.MMB's disks (acorn-tango).
 *
 * The cores drive the card themselves (MMFS, AtoMMC); the FPGA gives it to the Pico only while the machine is held in
 * reset (fpga/common/acorn_sdc.vhd). So everything the menu needs from it is read at the start, before the "ready"
 * action lets the machine go: BEEB.MMB's catalogue, the names of its formatted disks.
 *
 * BEEB.MMB is one or more parts of 511 disks: an 8 KB table (16 bytes a disk: the name in the first 12, its state in
 * the last: 00 locked, 0F unlocked, F0 not formatted, FF not there; the first 16 bytes are the header), then the disks,
 * 200 KB each. "*DIN <number>" counts through the parts. */
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "../debug.h"
#include "../sdc.h"
#include "../sysctrl.h"
#include "acorn.h"

#define MMB_FILE  CARD_MOUNTPOINT "/BEEB.MMB"
#define MMB_DISK  (200u * 1024u)
#define MMB_PART  (0x2000u + 511u * MMB_DISK)
#define MMB_PARTS 16

typedef struct {
  uint16_t number;
  char name[13];
} disk_t;

static disk_t *disks;
static int ndisks;
static int card_result = -2;    // -2 not tried, -1 no card, 0 card but no BEEB.MMB, 1 read
static unsigned read_ms;

void acorn_card_hold(void) {
  if(acorn_present()) sys_set_val('R', 1);
}

static bool formatted(const uint8_t *e) {
  return e[15] == 0x00 || e[15] == 0x0f;
}

void acorn_card_read(void) {
  if(!acorn_present()) return;
  TickType_t t0 = xTaskGetTickCount();
  FIL f;
  DIR d;

  sdc_lock();
  FRESULT r = f_opendir(&d, CARD_MOUNTPOINT "/");   // does the card answer at all
  if(r != FR_OK) {
    sdc_unlock();
    card_result = -1;
    debugf("acorn: no card (%d)", r);
    return;
  }
  f_closedir(&d);
  card_result = 0;
  if(f_open(&f, MMB_FILE, FA_READ) != FR_OK) {
    sdc_unlock();
    debugf("acorn: no " MMB_FILE);
    return;
  }

  int parts = (int)((f_size(&f) + MMB_PART - 1) / MMB_PART);
  if(parts > MMB_PARTS) parts = MMB_PARTS;
  static uint8_t table[0x2000];   // one part's table, read in one go

  // twice through: count, then keep (the list stays for as long as the Pico runs)
  for(int pass = 0; pass < 2; pass++) {
    int n = 0;
    for(int p = 0; p < parts; p++) {
      UINT br = 0;
      if(f_lseek(&f, (FSIZE_t)p * MMB_PART) != FR_OK || f_read(&f, table, sizeof(table), &br) != FR_OK || br != sizeof(table))
        break;
      for(int i = 0; i < 511; i++) {
        const uint8_t *e = table + 16 + 16 * i;
        if(!formatted(e)) continue;
        if(pass && n < ndisks) {
          disks[n].number = (uint16_t)(p * 511 + i);
          memcpy(disks[n].name, e, 12);
          disks[n].name[12] = 0;
          for(int k = 11; k >= 0 && (disks[n].name[k] == ' ' || disks[n].name[k] == 0); k--) disks[n].name[k] = 0;
        }
        n++;
      }
      if(!pass) acorn_card_hold();   // the hold lasts 3 s: renew it on the way
    }
    if(!pass) {
      ndisks = n;
      disks = n ? pvPortMalloc(n * sizeof(disk_t)) : NULL;
      if(!disks) ndisks = 0;
    }
  }
  f_close(&f);
  sdc_unlock();
  card_result = 1;
  read_ms = (unsigned)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS);
  debugf("acorn: %d disks in " MMB_FILE ", %d parts, %u ms", ndisks, parts, read_ms);
}

int acorn_disk_count(void) {
  return ndisks;
}

const char *acorn_disk(int n, int *number) {
  if(n < 0 || n >= ndisks) return NULL;
  if(number) *number = disks[n].number;
  return disks[n].name;
}

void acorn_card_report(char *out, int size) {
  switch(card_result) {
  case -2: snprintf(out, size, "card: not read\r\n"); break;
  case -1: snprintf(out, size, "card: none (or the core has no card access)\r\n"); break;
  case 0:  snprintf(out, size, "card: mounted, no BEEB.MMB\r\n"); break;
  default:
    snprintf(out, size, "card: %d disks in BEEB.MMB (read in %u ms), first %d %s, last %d %s\r\n", ndisks, read_ms,
             ndisks ? disks[0].number : -1, ndisks ? disks[0].name : "-",
             ndisks ? disks[ndisks - 1].number : -1, ndisks ? disks[ndisks - 1].name : "-");
  }
}
