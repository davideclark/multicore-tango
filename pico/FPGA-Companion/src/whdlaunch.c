/* The WHDLoad launch floppy (amiga-tango): /sd/Launcher/whdlaunch.adf, put in DF0 by Play WHDLoad.
 *
 * Same disk as tools/whdlaunch.py in the main repo: an 880K OFS volume WHDLAUNCH without boot code (so the
 * Amiga skips it and boots from DH0) holding one file, "launch", an AmigaDOS script of exactly 488 bytes in
 * block 883. S:User-Startup on the hard disk finds the volume and runs the script, which starts the game with
 * WHDLoad from DH1.
 *
 * Shell (telnet and Bluetooth), for the touch screens (the web launcher writes the same block over FTP):
 *   whd <drawer> <slave> [<arg>...]    e.g. whd "DH1:M/Menace" "Menace.Slave" PRELOAD
 * Each word may be in double quotes (\" and \\ inside). The script becomes
 *   cd "<drawer>"
 *   WHDLoad SLAVE="<slave>" <arg> <arg>...
 * padded to 488 bytes with ";" lines, byte for byte what tools/whdlaunch.py script() writes. The file is made
 * if it is missing; it must not be mounted (eject DF0 first). Replies "OK" or "ERROR: ...". */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "sdc.h"
#include "whdlaunch.h"

#define LAUNCH_DIR     CARD_MOUNTPOINT "/Launcher"
#define LAUNCH_REL     "Launcher/whdlaunch.adf"
#define LAUNCH_PATH    CARD_MOUNTPOINT "/" LAUNCH_REL
#define BLK            512
#define BLOCKS         1760
#define ROOT           880
#define BITMAP         881
#define HEADER         882
#define DATA           883
#define SCRIPT_SIZE    488
#define MAX_WORDS      16

static void put32(uint8_t *p, uint32_t v) {
  p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static uint32_t get32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* the longs of a header or data block add up to zero */
static void checksum(uint8_t *b, int at) {
  uint32_t sum = 0;
  put32(b + at, 0);
  for(int i = 0; i < BLK / 4; i++) sum += get32(b + i * 4);
  put32(b + at, -sum);
}

static int name_hash(const char *s) {
  uint32_t h = strlen(s);
  for(; *s; s++) {
    char c = *s;
    if(c >= 'a' && c <= 'z') c -= 32;
    h = (h * 13 + (uint8_t)c) & 0x7ff;
  }
  return h % 72;
}

static void bstr(uint8_t *b, int at, const char *s) {
  b[at] = strlen(s);
  memcpy(b + at + 1, s, strlen(s));
}

/* the shell line's words: plain, or "quoted" with \" and \\; false if there are too many or one is unclosed */
static bool split(const char *s, char *buf, size_t size, char *words[], int *n) {
  size_t o = 0;
  *n = 0;
  for(;;) {
    while(*s == ' ') s++;
    if(!*s) return true;
    if(*n == MAX_WORDS) return false;
    words[(*n)++] = buf + o;
    if(*s == '"') {
      for(s++; *s != '"'; s++) {
        if(!*s) return false;
        if(*s == '\\' && (s[1] == '"' || s[1] == '\\')) s++;
        if(o + 1 >= size) return false;
        buf[o++] = *s;
      }
      s++;
    } else {
      for(; *s && *s != ' '; s++) {
        if(o + 1 >= size) return false;
        buf[o++] = *s;
      }
    }
    if(o + 1 >= size) return false;
    buf[o++] = '\0';
  }
}

static bool mounted(void) {
  bool m = false;
  sdc_lock();
  for(int d = 0; d < MAX_DRIVES && !m; d++) {
    const char *name = sdc_get_image_name(d), *cwd = sdc_get_cwd(d);
    if(!name) continue;
    char full[200];
    snprintf(full, sizeof(full), "%s/%s", cwd ? cwd : CARD_MOUNTPOINT, name);
    const char *rel = full;
    if(!strncmp(rel, CARD_MOUNTPOINT, strlen(CARD_MOUNTPOINT))) rel += strlen(CARD_MOUNTPOINT);
    while(*rel == '/') rel++;
    m = !strcasecmp(rel, LAUNCH_REL);
  }
  sdc_unlock();
  return m;
}

static bool write_block(FIL *f, uint32_t block, const uint8_t *data) {
  UINT done = 0;
  return f_lseek(f, (FSIZE_t)block * BLK) == FR_OK && f_write(f, data, BLK, &done) == FR_OK && done == BLK;
}

/* the empty disk's blocks other than the script: boot block, root, bitmap, file header */
static bool write_disk(FIL *f, uint8_t *b) {
  memset(b, 0, BLK);
  memcpy(b, "DOS", 4);                /* no boot code and no boot checksum: not bootable */
  put32(b + 8, ROOT);
  if(!write_block(f, 0, b)) return false;
  memset(b, 0, BLK);
  if(!write_block(f, 1, b)) return false;

  memset(b, 0, BLK);                  /* root */
  put32(b + 0, 2);
  put32(b + 12, 72);
  put32(b + 24 + 4 * name_hash("launch"), HEADER);
  put32(b + 0x138, 0xffffffff);
  put32(b + 0x13c, BITMAP);
  bstr(b, 0x1b0, "WHDLAUNCH");
  put32(b + 0x1fc, 1);
  checksum(b, 20);
  if(!write_block(f, ROOT, b)) return false;

  memset(b, 0, BLK);                  /* bitmap: 1 = free, from block 2 */
  for(int i = 0; i < BLOCKS - 2; i++) {
    int blk = i + 2;
    if(blk == ROOT || blk == BITMAP || blk == HEADER || blk == DATA) continue;
    uint8_t *w = b + 4 + (i / 32) * 4;
    put32(w, get32(w) | (1u << (i % 32)));
  }
  uint32_t sum = 0;
  for(int i = 1; i < BLK / 4; i++) sum += get32(b + i * 4);
  put32(b, -sum);
  if(!write_block(f, BITMAP, b)) return false;

  memset(b, 0, BLK);                  /* file header */
  put32(b + 0, 2);
  put32(b + 4, HEADER);
  put32(b + 8, 1);
  put32(b + 16, DATA);
  put32(b + 24 + 71 * 4, DATA);
  put32(b + 0x144, SCRIPT_SIZE);
  bstr(b, 0x1b0, "launch");
  put32(b + 0x1f4, ROOT);
  put32(b + 0x1fc, 0xfffffffd);       /* ST_FILE */
  checksum(b, 20);
  return write_block(f, HEADER, b);
}

void whdlaunch_command(const char *args, whdlaunch_out_fn out, void *ctx) {
  static char buf[256];
  static uint8_t b[BLK];
  static FIL f;                       /* FIL holds a sector buffer: too big for the shell task's stack */
  char *w[MAX_WORDS];
  int n;
  if(!split(args, buf, sizeof(buf), w, &n) || n < 2) {
    out(ctx, "usage: whd <drawer> <slave> [<arg>...]\r\n");
    return;
  }
  for(int i = 0; i < n; i++)
    if(strpbrk(w[i], "\r\n") || (i < 2 && strchr(w[i], '"'))) {
      out(ctx, "ERROR: a word holds a line break, or the drawer or slave a quote\r\n");
      return;
    }

  /* the script, as tools/whdlaunch.py script() */
  char *s = (char *)b + 24;
  int len = snprintf(s, SCRIPT_SIZE, "cd \"%s\"\nWHDLoad SLAVE=\"%s\"", w[0], w[1]);
  for(int i = 2; i < n && len < SCRIPT_SIZE; i++)
    len += snprintf(s + len, SCRIPT_SIZE - len, " %s", w[i]);
  if(len > SCRIPT_SIZE - 3) {
    out(ctx, "ERROR: launch line too long\r\n");
    return;
  }
  s[len++] = '\n';
  while(len + 2 <= SCRIPT_SIZE) { s[len++] = ';'; s[len++] = '\n'; }
  if(len < SCRIPT_SIZE) s[len++] = '\n';
  put32(b + 0, 8);                    /* T_DATA */
  put32(b + 4, HEADER);
  put32(b + 8, 1);
  put32(b + 12, SCRIPT_SIZE);
  put32(b + 16, 0);
  checksum(b, 20);

  if(mounted()) {
    out(ctx, "ERROR: " LAUNCH_REL " is in a drive: eject it first\r\n");
    return;
  }
  sdc_lock();
  bool fresh = false, ok;
  FRESULT r = f_open(&f, LAUNCH_PATH, FA_OPEN_EXISTING | FA_WRITE);
  if(r == FR_OK && f_size(&f) != (FSIZE_t)BLOCKS * BLK) { f_close(&f); r = FR_NO_FILE; }
  if(r != FR_OK) {
    FRESULT m = f_mkdir(LAUNCH_DIR);
    r = (m == FR_OK || m == FR_EXIST) ? f_open(&f, LAUNCH_PATH, FA_CREATE_ALWAYS | FA_WRITE) : m;
    /* 880K without writing it all (as disks.c newdisk): the bitmap marks the unwritten blocks free */
    fresh = r == FR_OK && f_lseek(&f, (FSIZE_t)BLOCKS * BLK) == FR_OK && f_tell(&f) == (FSIZE_t)BLOCKS * BLK;
    if(r == FR_OK && !fresh) { f_close(&f); r = FR_DISK_ERR; }
  }
  if(r != FR_OK) {
    sdc_unlock();
    out(ctx, "ERROR: cannot open " LAUNCH_REL "\r\n");
    return;
  }
  static uint8_t data[BLK];
  memcpy(data, b, BLK);
  ok = (!fresh || write_disk(&f, b)) && write_block(&f, DATA, data);
  ok = f_close(&f) == FR_OK && ok;
  sdc_unlock();
  out(ctx, ok ? (fresh ? "OK made\r\n" : "OK\r\n") : "ERROR: write failed\r\n");
}

/* whddone <floppy>: has the Amiga finished the slave update on this update floppy (a path on the card, e.g.
 * Launcher/whdupdate/games-2515.adf)? The update script writes a file "done" onto the floppy after the copy worked;
 * a file "reports", put on when the floppy is made, says the floppy records it (tools/whdupdate.py in the main repo,
 * docs/whdupdate-done-2026-12-03.md). Each has its own slot in the root block's hash table, so one block read tells.
 * Replies "whddone: done", "whddone: not done", "whddone: unknown" (an older floppy, or not a floppy) or
 * "ERROR: ...". Read-only: safe while the floppy is in a drive and the Amiga runs. */
void whdlaunch_done_command(const char *args, whdlaunch_out_fn out, void *ctx) {
  static char buf[160];
  char *words[MAX_WORDS];
  int n = 0;
  if(!split(args, buf, sizeof(buf), words, &n) || n != 1) {
    out(ctx, "usage: whddone <floppy>\r\n");
    return;
  }
  if(strstr(words[0], "..") || words[0][0] == '/') {
    out(ctx, "ERROR: a path on the card, e.g. Launcher/whdupdate/games-0001.adf\r\n");
    return;
  }
  static char path[sizeof(CARD_MOUNTPOINT) + 1 + sizeof(buf)];
  snprintf(path, sizeof(path), CARD_MOUNTPOINT "/%s", words[0]);

  static FIL f;   /* FIL holds a sector buffer: too big for the shell task's stack */
  static uint8_t b[BLK];
  UINT got = 0;
  sdc_lock();
  FRESULT r = f_open(&f, path, FA_OPEN_EXISTING | FA_READ);
  bool ok = r == FR_OK && f_lseek(&f, (FSIZE_t)ROOT * BLK) == FR_OK && f_read(&f, b, BLK, &got) == FR_OK;
  if(r == FR_OK) f_close(&f);
  sdc_unlock();
  if(r == FR_NO_FILE || r == FR_NO_PATH) {
    out(ctx, "ERROR: no such file\r\n");
    return;
  }
  if(!ok) {
    out(ctx, "ERROR: cannot read the file\r\n");
    return;
  }
  /* a root block: T_HEADER at the start, ST_ROOT at the end */
  if(got < BLK || get32(b) != 2 || get32(b + BLK - 4) != 1 || !get32(b + 24 + 4 * name_hash("reports"))) {
    out(ctx, "whddone: unknown\r\n");
    return;
  }
  out(ctx, get32(b + 24 + 4 * name_hash("done")) ? "whddone: done\r\n" : "whddone: not done\r\n");
}
