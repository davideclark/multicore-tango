/* acorn_disks.c: the SD card and BEEB.MMB's disks (acorn-tango).
 *
 * What the menu needs from the card is read at the start, before the "ready" action lets the machine go: BEEB.MMB's
 * catalogue, the names of its formatted disks. After that see "the card while the machine runs" below.
 *
 * BEEB.MMB is one or more parts of 511 disks: an 8 KB table (16 bytes a disk: the name in the first 12, its state in
 * the last: 00 locked, 0F unlocked, F0 not formatted, FF not there; the first 16 bytes are the header), then the disks,
 * 200 KB each. "*DIN <number>" counts through the parts.
 *
 * The Atom doesn't use BEEB.MMB: its titles are the Atom Software Archive's (folder ASA, web/atom.py). ASA/MNUG/MENU2
 * lists them all: a 22-byte file header, then per title 2 bytes (bits 0-10 its number), a publisher byte, one or more
 * bytes with bit 7 set (collections), the name, 0. Each title has a small program in ASA/MNUG with its number as its
 * name, which starts it: "*CWD /ASA/MNUG", "*RUN <number>". Titles without that program are left out. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "../debug.h"
#include "../hid.h"
#include "../sdc.h"
#include "../sysctrl.h"
#include "acorn.h"

#define MMB_FILE  CARD_MOUNTPOINT "/BEEB.MMB"
#define MMB_DISK  (200u * 1024u)
#define MMB_PART  (0x2000u + 511u * MMB_DISK)
#define MMB_PARTS 16

#define ASA_DIR   CARD_MOUNTPOINT "/ASA/MNUG"

typedef struct {
  uint16_t number;
  const char *name;
} disk_t;

static disk_t *disks;          // BEEB.MMB's
static int ndisks;
static char *disk_names;       // 13 bytes a disk
static disk_t *atoms;          // the Atom archive's titles
static int natoms;
static char *atom_names;       // MENU2 itself, the names ended in place
static int atom_result = -2;   // -2 not tried, 0 no archive, 1 read
static int card_result = -2;    // -2 not tried, -1 no card, 0 card but no BEEB.MMB, 1 read
static unsigned read_ms;

void acorn_card_hold(void) {
  if(acorn_present()) sys_set_val('R', 1);
}

/* ---------------- the card while the machine runs (FTP over WiFi, settings saved to the card) ----------------
 * Cores since 2026-12-24 (fpga/acorn/acorn_sdc.vhd) let the Pico and the machine take turns, sector by sector. What the
 * machine writes decides what is safe (docs/card-format-acorn.md):
 *   Beeb, Master, Electron   MMFS writes only inside BEEB.MMB and keeps a disk's catalogue in memory: everything is
 *                            shared but writes into that file
 *   Atom                     AtoMMC writes files itself and keeps parts of the card's tables in memory: only reads are
 *                            shared, and only between sdc_lock_read() and sdc_unlock(): what FatFs remembered of the
 *                            tables is forgotten before and after, so no write is ever based on it
 * Everything else, and all of it with an older core, holds the machine in its power-up reset. The keeper renews that
 * hold; 4 s after the last such sector it lets the machine go, which starts it afresh. If anything was written, the
 * lists are read again first (a disk added to BEEB.MMB shows in the menu). */
static bool shares;                    // this core shares the card
static bool is_atom;
static volatile bool reading;          // the holder of sdc_lock() only reads (Atom)
static volatile bool whole;            // BEEB.MMB itself is being deleted or replaced: nothing is shared until the hold ends
static LBA_t mmb_first;                // BEEB.MMB's sectors; it lies in one piece (MMFS needs that)
static uint32_t mmb_count;             // 0: not known

static bool may_share(unsigned long sector, bool write) {
  if(!shares || whole) return false;
  if(is_atom) return reading && !write;
  if(!write) return true;
  return mmb_count && (sector < mmb_first || sector - mmb_first >= mmb_count);
}

static volatile bool card_mine = true, card_claimed, card_written;
static volatile TickType_t card_used;
static TaskHandle_t keeper;
SemaphoreHandle_t sdc_lock_handle(void);          /* sdc.c */
static void card_read_locked(void);

static void keeper_task(void *p) {
  (void)p;
  TickType_t renewed = 0;
  for(;;) {
    vTaskDelay(pdMS_TO_TICKS(250));
    if(!card_claimed) continue;
    TickType_t now = xTaskGetTickCount();
    if(now - card_used > pdMS_TO_TICKS(4000) && xSemaphoreTake(sdc_lock_handle(), 0) == pdTRUE) {
      if(card_written) {
        card_written = false;
        card_read_locked();
      }
      if(is_atom) sdc_forget_tables();         // the Atom may change them from now on
      whole = false;
      card_claimed = false;
      card_mine = false;
      xSemaphoreGive(sdc_lock_handle());
      acorn_trace("card back to the machine");
      sys_set_val('R', 0);
      continue;
    }
    if(now - renewed > pdMS_TO_TICKS(1000)) {   // the FPGA lets go of a hold 3 s after the last R=1
      sys_set_val('R', 1);
      renewed = now;
    }
  }
}

bool acorn_card_need(unsigned long sector, bool write) {
  if(!acorn_present_cached()) return false;
  if(may_share(sector, write)) return false;
  card_used = xTaskGetTickCount();
  if(write) card_written = true;
  if(card_mine) return false;
  sys_set_val('R', 1);
  card_mine = true;
  card_claimed = true;
  if(!keeper) xTaskCreate(keeper_task, "acorn_card", 512, NULL, 2, &keeper);
  return true;
}

// sdc_lock_read() and the sdc_unlock() after it: true = forget FatFs's tables now
bool acorn_card_reader(bool on) {
  if(on) return reading = shares && is_atom && !card_mine;
  bool was = reading;
  reading = false;
  return was;
}

// FTP is about to delete, rename or replace this file (sdc locked by the caller)
void acorn_card_replacing(const char *path) {
  if(shares && !is_atom && !strcasecmp(path, "BEEB.MMB")) whole = true;
}

void acorn_card_started(void) {
  if(acorn_present()) {
    is_atom = acorn_machine() == ACORN_ATOM;
    shares = sdc_core_shares();
    if(is_atom) sdc_forget_tables();
  }
  card_written = false;
  card_mine = false;
}

static void atom_read(void);

static bool formatted(const uint8_t *e) {
  return e[15] == 0x00 || e[15] == 0x0f;
}

static void lists_free(void);

void acorn_card_read(void) {
  if(!acorn_present()) return;
  sdc_lock();
  card_read_locked();
  sdc_unlock();
}

static void card_read_locked(void) {
  TickType_t t0 = xTaskGetTickCount();
  FIL f;
  DIR d;

  lists_free();
  FRESULT r = f_opendir(&d, CARD_MOUNTPOINT "/");   // does the card answer at all
  if(r != FR_OK) {
    card_result = -1;
    debugf("acorn: no card (%d)", r);
    return;
  }
  f_closedir(&d);
  card_result = 0;
  atom_read();
  acorn_card_hold();
  mmb_count = 0;
  if(f_open(&f, MMB_FILE, FA_READ) != FR_OK) {
    read_ms = (unsigned)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS);
    debugf("acorn: no " MMB_FILE);
    return;
  }

  if(f.obj.sclust >= 2) {
    mmb_first = f.obj.fs->database + (LBA_t)f.obj.fs->csize * (f.obj.sclust - 2);
    mmb_count = (uint32_t)((f_size(&f) + 511) / 512);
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
          char *name = disk_names + 13 * n;
          disks[n].number = (uint16_t)(p * 511 + i);
          disks[n].name = name;
          memcpy(name, e, 12);
          name[12] = 0;
          for(int k = 11; k >= 0 && (name[k] == ' ' || name[k] == 0); k--) name[k] = 0;
        }
        n++;
      }
      if(!pass) acorn_card_hold();   // the hold lasts 3 s: renew it on the way
    }
    if(!pass) {
      ndisks = n;
      disks = n ? pvPortMalloc(n * sizeof(disk_t)) : NULL;
      disk_names = n ? pvPortMalloc(n * 13) : NULL;
      if(!disks || !disk_names) ndisks = 0;
    }
  }
  f_close(&f);
  card_result = 1;
  read_ms = (unsigned)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS);
  debugf("acorn: %d disks in " MMB_FILE ", %d parts, %u ms", ndisks, parts, read_ms);
}

// the Atom archive's titles (sdc locked by the caller)
static void atom_read(void) {
  static uint8_t have[2048 / 8];   // which numbers have their program in ASA/MNUG
  DIR d;
  FILINFO fi;
  FIL f;
  atom_result = 0;
  if(f_opendir(&d, ASA_DIR) != FR_OK) return;
  memset(have, 0, sizeof(have));
  int programs = 0;
  while(f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
    if(fi.fattrib & AM_DIR) continue;
    char *end;
    long v = strtol(fi.fname, &end, 10);
    if(*end || end == fi.fname || v < 0 || v >= 2048) continue;
    have[v >> 3] |= (uint8_t)(1 << (v & 7));
    programs++;
  }
  f_closedir(&d);
  acorn_card_hold();
  if(f_open(&f, ASA_DIR "/MENU2", FA_READ) != FR_OK) return;
  UINT size = (UINT)f_size(&f), br = 0;
  char *buf = size > 22 && size < 65536 ? pvPortMalloc(size + 1) : NULL;
  if(!buf || f_read(&f, buf, size, &br) != FR_OK || br != size) {
    f_close(&f);
    if(buf) vPortFree(buf);
    return;
  }
  f_close(&f);
  buf[size] = 0;

  // twice through: count, then keep
  for(int pass = 0; pass < 2; pass++) {
    int n = 0;
    UINT p = 22;
    while(p + 3 < size) {
      int number = ((uint8_t)buf[p] | (uint8_t)buf[p + 1] << 8) & 0x7ff;
      p += 3;
      while(p < size && (buf[p] & 0x80)) p++;
      char *name = buf + p;
      while(p < size && buf[p]) p++;
      if(p >= size) break;
      p++;                                    // past the 0
      if(!(have[number >> 3] & (1 << (number & 7)))) continue;
      if(pass) {
        while(*name == ' ') name++;
        for(char *e = name + strlen(name); e > name && e[-1] == ' '; ) *--e = 0;
        atoms[n].number = (uint16_t)number;
        atoms[n].name = name;
      }
      n++;
    }
    if(!pass) {
      natoms = n;
      atoms = n ? pvPortMalloc(n * sizeof(disk_t)) : NULL;
      if(!atoms) { natoms = 0; vPortFree(buf); return; }
    }
  }
  atom_names = buf;
  atom_result = 1;
  debugf("acorn: %d Atom titles (%d programs)", natoms, programs);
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
  case 0:  snprintf(out, size, "card: mounted, no BEEB.MMB, %d Atom titles (read in %u ms)\r\n", natoms, read_ms); break;
  default:
    snprintf(out, size, "card: %d disks in BEEB.MMB, %d Atom titles (read in %u ms), first %d %s, last %d %s\r\n", ndisks,
             natoms, read_ms, ndisks ? disks[0].number : -1, ndisks ? disks[0].name : "-",
             ndisks ? disks[ndisks - 1].number : -1, ndisks ? disks[ndisks - 1].name : "-");
  }
  size_t n = strlen(out);
  if(shares && card_result >= 0) snprintf(out + n, size - n, "card shared while it runs%s\r\n", is_atom ? " (reading only)" : "");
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

static disk_t *list;          // the running machine's list: BEEB.MMB's disks or the Atom's titles

static int cmp_disks(const void *a, const void *b) {
  const disk_t *x = &list[*(const int16_t *)a], *y = &list[*(const int16_t *)b];
  int r = strcasecmp(x->name, y->name);
  return r ? r : (int)x->number - (int)y->number;
}

static int16_t *sorted;      // the running machine's disks, by name
static int nsorted = -1, sorted_for = -1;
static sdc_dir_entry_t *entries;
static char letter_names[27][2];
static char up_name[] = "..";
static char shown_letter[2];

// before the card is read again
static void lists_free(void) {
  if(sorted) vPortFree(sorted);
  sorted = NULL;
  nsorted = sorted_for = -1;
  if(disks) vPortFree(disks);
  if(disk_names) vPortFree(disk_names);
  if(atoms) vPortFree(atoms);
  if(atom_names) vPortFree(atom_names);
  disks = atoms = NULL;
  disk_names = atom_names = NULL;
  ndisks = natoms = 0;
  atom_result = -2;
}

static void sort_for(int m) {
  if(sorted_for == m) return;
  if(sorted) vPortFree(sorted);
  int n = m == ACORN_ATOM ? natoms : ndisks;
  list = m == ACORN_ATOM ? atoms : disks;
  sorted = n ? pvPortMalloc(n * sizeof(int16_t)) : NULL;
  nsorted = 0;
  for(int i = 0; sorted && i < n; i++)
    if(m == ACORN_ATOM || for_machine(&list[i], m)) sorted[nsorted++] = (int16_t)i;
  qsort(sorted, nsorted, sizeof(int16_t), cmp_disks);
  sorted_for = m;
}

const char *acorn_disk_why_not(void) {
  int m = acorn_machine();
  if(card_result == -1) return "No SD card was found at the start";
  if(m == ACORN_ATOM && atom_result <= 0) return "No Atom archive (ASA) on the SD card";
  if(m != ACORN_ATOM && card_result <= 0) return "No BEEB.MMB on the SD card";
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
      for(int i = 0; i < nsorted && !any; i++) any = letter_of(list[sorted[i]].name) == all[k];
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
    for(int i = 0; i < nsorted; i++) if(letter_of(list[sorted[i]].name) == letter[0]) count++;
    entries = pvPortMalloc((count + 1) * sizeof(sdc_dir_entry_t));
    if(!entries) return NULL;
    entries[n++] = (sdc_dir_entry_t){ up_name, 0, 1, NULL };
    for(int i = 0; i < nsorted; i++) {
      const disk_t *d = &list[sorted[i]];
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

static void type_line(const char *s, int m) {
  for(; *s; s++) {
    uint8_t usage;
    bool shift;
    if(!acorn_keys_place(*s, &usage, &shift)) continue;
    if(shift) hid_key(K_SHIFT, HID_KEY_DOWN);
    hid_key(usage, HID_KEY_TAP);           // 50 ms down
    if(shift) hid_key(K_SHIFT, HID_KEY_UP);
    // the Electron loses keys that come faster; the Atom's ROM takes a key only after all are up, and 0.1 s more
    vTaskDelay(pdMS_TO_TICKS(m == ACORN_ATOM ? 150 : 40));
  }
}

// an Atom title: the power-up reset (the card interface on, as after a power-on), then its program in the archive
static void start_atom(int number) {
  char line[24];
  type_line("*CWD /ASA/MNUG\r", ACORN_ATOM);
  vTaskDelay(pdMS_TO_TICKS(1500));         // no keyboard buffer: the card must be done first
  snprintf(line, sizeof(line), "*RUN %d\r", number);
  type_line(line, ACORN_ATOM);
  debugf("acorn: Atom title %d", number);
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

  if(m == ACORN_ATOM) {
    start_atom(number);
    starting = false;
    vTaskDelete(NULL);
    return;
  }

  // a second side chosen: its first side goes in drive 0 and boots, as with a real double-sided disk
  if(number > 0 && second_side(number - 1) == number) number--;
  int second = second_side(number);

  char line[24];
  snprintf(line, sizeof(line), "*DIN 0 %d\r", number);
  type_line(line, m);
  vTaskDelay(pdMS_TO_TICKS(1500));         // MMFS has finished with the card (typed sooner, the next line lost letters)
  if(second >= 0) {
    snprintf(line, sizeof(line), "*DIN 2 %d\r", second);
    type_line(line, m);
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
