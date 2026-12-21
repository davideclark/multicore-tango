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
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "task.h"

#include "../debug.h"
#include "../hid.h"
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

/* ---------------- the menu's list: letters, then the disks under one ---------------- */

// which disks a machine can use: from 511 on (and names with ELK) the collection is for the Electron (web/library.py)
static bool for_machine(const disk_t *d, int m) {
  bool elk = d->number >= 511 || strstr(d->name, "ELK") != NULL;
  return m == ACORN_ELECTRON ? elk : !elk;
}

static char letter_of(const char *name) {
  char c = name[0];
  if(c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
  return c >= 'A' && c <= 'Z' ? c : '#';
}

static int cmp_disks(const void *a, const void *b) {
  const disk_t *x = &disks[*(const int16_t *)a], *y = &disks[*(const int16_t *)b];
  int r = strcasecmp(x->name, y->name);
  return r ? r : (int)x->number - (int)y->number;
}

static int16_t *sorted;      // the running machine's disks, by name
static int nsorted = -1, sorted_for = -1;
static sdc_dir_entry_t *entries;
static char letter_names[27][2];
static char up_name[] = "..";
static char shown_letter[2];

static void sort_for(int m) {
  if(sorted_for == m) return;
  if(sorted) vPortFree(sorted);
  sorted = ndisks ? pvPortMalloc(ndisks * sizeof(int16_t)) : NULL;
  nsorted = 0;
  for(int i = 0; sorted && i < ndisks; i++)
    if(for_machine(&disks[i], m)) sorted[nsorted++] = (int16_t)i;
  qsort(sorted, nsorted, sizeof(int16_t), cmp_disks);
  sorted_for = m;
}

const char *acorn_disk_why_not(void) {
  int m = acorn_machine();
  if(m == ACORN_ATOM) return "Not on the Atom: it doesn't use BEEB.MMB";
  if(card_result == -1) return "No SD card was found at the start";
  if(card_result <= 0) return "No BEEB.MMB on the SD card";
  sort_for(m);
  if(nsorted <= 0) return "No disks for this machine";
  return NULL;
}

const char *acorn_disk_letter(void) {
  return shown_letter;
}

struct sdc_dir *acorn_disk_dir(const char *letter) {
  int m = acorn_machine();
  sort_for(m);
  if(entries) vPortFree(entries);
  entries = NULL;
  int n = 0;
  if(!letter) {
    // the letters that have disks
    shown_letter[0] = 0;
    entries = pvPortMalloc(27 * sizeof(sdc_dir_entry_t));
    if(!entries) return NULL;
    const char *all = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for(int k = 0; k < 27; k++) {
      bool any = false;
      for(int i = 0; i < nsorted && !any; i++) any = letter_of(disks[sorted[i]].name) == all[k];
      if(!any) continue;
      letter_names[k][0] = all[k];
      letter_names[k][1] = 0;
      entries[n] = (sdc_dir_entry_t){ letter_names[k], 0, 1, NULL };
      if(n) entries[n - 1].next = &entries[n];
      n++;
    }
  } else {
    // "..", then the disks under the letter
    shown_letter[0] = letter[0];
    shown_letter[1] = 0;
    int count = 0;
    for(int i = 0; i < nsorted; i++) if(letter_of(disks[sorted[i]].name) == letter[0]) count++;
    entries = pvPortMalloc((count + 1) * sizeof(sdc_dir_entry_t));
    if(!entries) return NULL;
    entries[n++] = (sdc_dir_entry_t){ up_name, 0, 1, NULL };
    for(int i = 0; i < nsorted; i++) {
      const disk_t *d = &disks[sorted[i]];
      if(letter_of(d->name) != letter[0]) continue;
      entries[n] = (sdc_dir_entry_t){ (char *)d->name, d->number, 0, NULL };
      entries[n - 1].next = &entries[n];
      n++;
    }
  }
  return n ? entries : NULL;
}

/* ---------------- starting a disk: as the web launcher does it (web/server.py) ---------------- */

#define K_SHIFT 0xe1
#define K_CTRL  0xe0
#define K_CAPS  0x39
#define K_BREAK 0x45

static volatile bool starting;

static const disk_t *find(int number) {
  for(int i = 0; i < ndisks; i++) if(disks[i].number == number) return &disks[i];
  return NULL;
}

// The second side of a double-sided disk is a disk of its own, the next one: "...0" then "...1" (Beeb) or "...2"
// (Electron), in the part of the collection where that holds; Bad Apple's side 2 was added by tools/bad_apple.py.
// The same rule as web/library.py's. Returns the second side of first, or -1.
static int second_side(int first) {
  const disk_t *a = find(first), *b = find(first + 1);
  if(!a || !b) return -1;
  if(!strcasecmp(a->name, "BAD APPLE") && !strcasecmp(b->name, "BAD APPLE 2")) return first + 1;
  size_t len = strlen(a->name);
  if(!len || a->name[len - 1] != '0' || strlen(b->name) != len || first < 20 || first > 766 || (first >= 299 && first <= 352))
    return -1;
  if(strncasecmp(a->name, b->name, len - 1) || (b->name[len - 1] != '1' && b->name[len - 1] != '2')) return -1;
  return first + 1;
}

static void type_line(const char *s) {
  for(; *s; s++) {
    uint8_t usage;
    bool shift;
    if(!acorn_keys_place(*s, &usage, &shift)) continue;
    if(shift) hid_key(K_SHIFT, HID_KEY_DOWN);
    hid_key(usage, HID_KEY_TAP);           // 50 ms down
    if(shift) hid_key(K_SHIFT, HID_KEY_UP);
    vTaskDelay(pdMS_TO_TICKS(40));         // the Electron loses keys that come faster
  }
}

static void start_task(void *p) {
  int number = (int)(intptr_t)p, m = acorn_machine();
  vTaskDelay(pdMS_TO_TICKS(300));          // the key or button that chose it goes up first
  debugf("acorn: starting disk %d on machine %d", number, m);

  // let go of what may count as held (an A500's Caps Lock), then the power-up reset: the ROMs afresh, BASIC after it
  hid_key(K_CAPS, HID_KEY_TAP);
  hid_key(K_SHIFT, HID_KEY_TAP);
  hid_key(K_CTRL, HID_KEY_TAP);
  sys_run_action_by_name("reset");
  vTaskDelay(pdMS_TO_TICKS(m == 1 ? 4000 : m == ACORN_ELECTRON ? 3500 : 3000));

  // a second side chosen: its first side goes in drive 0 and boots, as with a real double-sided disk
  if(number > 0 && second_side(number - 1) == number) number--;
  int second = second_side(number);

  char line[24];
  snprintf(line, sizeof(line), "*DIN 0 %d\r", number);
  type_line(line);
  vTaskDelay(pdMS_TO_TICKS(1500));         // MMFS has finished with the card (typed sooner, the next line lost letters)
  if(second >= 0) {
    snprintf(line, sizeof(line), "*DIN 2 %d\r", second);
    type_line(line);
    vTaskDelay(pdMS_TO_TICKS(1500));
  }
  debugf("acorn: disk %d, second side %d", number, second);

  // Shift+Break; Shift stays down: the disk ROM looks at it late in the restart, later on the Electron
  hid_key(K_SHIFT, HID_KEY_DOWN);
  hid_key(K_BREAK, HID_KEY_TAP);
  vTaskDelay(pdMS_TO_TICKS(2000));
  hid_key(K_SHIFT, HID_KEY_UP);

  starting = false;
  vTaskDelete(NULL);
}

void acorn_disk_start(int number) {
  if(starting) return;
  starting = true;
  if(xTaskCreate(start_task, "acorn_disk", 1024, (void *)(intptr_t)number, 2, NULL) != pdPASS) starting = false;
}
