/* "My disks": named floppy disks the Amiga saves to, kept as /sd/Saved/<name>.adf.
 *
 * The touch screens keep no list of their own: this folder is the list, so both screens (and the
 * card in a PC reader, or FTP) always agree. Three shell commands (telnet and the BLE link):
 *
 *   ls [<dir>]      the files in a folder, one per line ("name" or "name/" for a folder), then "OK <n>"
 *   drives          "<n>: <path>" or "<n>: -" for each drive (NanoMig: 0-3 = DF0-DF3, 4/5 = DH0/DH1)
 *   newdisk <name>  creates Saved/<name>.adf, a formatted, empty OFS floppy whose volume name is <name>
 *
 * newdisk is quick enough to use while a game runs: the file is grown to 880K without writing it
 * (FatFS f_lseek past the end) and only the boot block, root block and bitmap are written. The
 * other blocks keep whatever the card held there, which AmigaDOS never reads: the bitmap marks
 * them free and a block is written before it is used. The layout is the one
 * tools/make_blank_adf.py writes (checked with amitools). Every FatFS call holds sdc_lock(), as
 * sdc.c and ftpd.c do, so the core's own floppy reads carry on in between. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "FreeRTOS.h"
#include "disks.h"
#include "sdc.h"

#define SAVED_DIR      CARD_MOUNTPOINT "/Saved"
#define LS_MAX         128          /* names per reply; the screens say when there are more */
#define NAME_MAX_LEN   30           /* an AmigaDOS volume name holds 30 characters */

#define ADF_BLOCK      512
#define ADF_BLOCKS     1760         /* 80 tracks x 2 sides x 11 sectors */
#define ADF_ROOT       (ADF_BLOCKS / 2)
#define ADF_BITMAP     (ADF_ROOT + 1)

bool mcu_hw_local_time(time_t *t);  /* rp2040/mcu_hw.c: from SNTP, false until it is known */

static void put32(uint8_t *p, uint32_t v) {
  p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static uint32_t get32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* header and bitmap blocks: the longs add up to zero */
static void block_checksum(uint8_t *b, int at) {
  uint32_t sum = 0;
  put32(b + at * 4, 0);
  for(int i = 0; i < ADF_BLOCK / 4; i++) sum += get32(b + i * 4);
  put32(b + at * 4, -sum);
}

void disks_ls(const char *args, disks_out_fn out, void *ctx) {
  while(*args == ' ') args++;
  char path[160];
  size_t len = strlen(args);
  while(len && (args[len - 1] == ' ' || args[len - 1] == '/')) len--;
  if(len + sizeof(CARD_MOUNTPOINT) + 1 > sizeof(path)) {
    out(ctx, "ERROR: name too long\r\n");
    return;
  }
  snprintf(path, sizeof(path), CARD_MOUNTPOINT "%s%.*s", len ? "/" : "", (int)len, args);

  DIR dir;
  FILINFO fno;
  sdc_lock();
  FRESULT r = f_opendir(&dir, path);
  sdc_unlock();
  if(r != FR_OK) {
    /* a folder that is not there yet (no disk was ever made) is simply empty */
    out(ctx, r == FR_NO_PATH || r == FR_NO_FILE ? "OK 0\r\n" : "ERROR: cannot read the folder\r\n");
    return;
  }
  int n = 0;
  bool more = false;
  for(;;) {
    sdc_lock();
    r = f_readdir(&dir, &fno);
    sdc_unlock();
    if(r != FR_OK || !fno.fname[0]) break;
    if(fno.fattrib & (AM_HID | AM_SYS)) continue;
    if(n == LS_MAX) { more = true; break; }
    char line[FF_MAX_LFN + 8];
    snprintf(line, sizeof(line), "%s%s\r\n", fno.fname, (fno.fattrib & AM_DIR) ? "/" : "");
    out(ctx, line);
    n++;
  }
  sdc_lock();
  f_closedir(&dir);
  sdc_unlock();
  char line[24];
  snprintf(line, sizeof(line), "OK %d%s\r\n", n, more ? " more" : "");
  out(ctx, line);
}

void disks_drives(disks_out_fn out, void *ctx) {
  for(int d = 0; d < MAX_DRIVES; d++) {
    char line[200];
    sdc_lock();  /* a mount from the OSD frees and replaces these names */
    const char *name = sdc_get_image_name(d), *cwd = sdc_get_cwd(d);
    if(name && cwd) {
      if(!strncasecmp(cwd, CARD_MOUNTPOINT, strlen(CARD_MOUNTPOINT))) cwd += strlen(CARD_MOUNTPOINT);
      while(*cwd == '/') cwd++;
      snprintf(line, sizeof(line), "%d: %s%s%s\r\n", d, cwd, *cwd ? "/" : "", name);
    } else {
      snprintf(line, sizeof(line), "%d: -\r\n", d);
    }
    sdc_unlock();
    out(ctx, line);
  }
  out(ctx, "OK\r\n");
}

/* a name that is a valid FAT file name and AmigaDOS volume name, and easy to show and type */
static bool name_ok(const char *name, size_t len) {
  if(len < 1 || len > NAME_MAX_LEN || name[0] == ' ' || name[0] == '.' || name[len - 1] == ' ' || name[len - 1] == '.')
    return false;
  for(size_t i = 0; i < len; i++) {
    unsigned char c = name[i];
    if(c < 0x20 || c > 0x7e || strchr("\\/:*?\"<>|;", c)) return false;
  }
  return true;
}

static bool write_at(FIL *f, uint32_t block, const uint8_t *data, UINT bytes) {
  UINT done = 0;
  sdc_lock();
  bool ok = f_lseek(f, (FSIZE_t)block * ADF_BLOCK) == FR_OK && f_write(f, data, bytes, &done) == FR_OK && done == bytes;
  sdc_unlock();
  return ok;
}

void disks_new(const char *args, disks_out_fn out, void *ctx) {
  while(*args == ' ') args++;
  size_t len = strlen(args);
  while(len && args[len - 1] == ' ') len--;
  if(!len) {
    out(ctx, "usage: newdisk <name>\r\n");
    return;
  }
  if(!name_ok(args, len)) {
    out(ctx, "ERROR: a name is 1-30 letters, digits or spaces, without \\ / : * ? \" < > | ;\r\n");
    return;
  }
  char path[sizeof(SAVED_DIR) + NAME_MAX_LEN + 8];
  snprintf(path, sizeof(path), SAVED_DIR "/%.*s.adf", (int)len, args);

  static FIL f;  /* FIL holds a sector buffer: too big for the shell task's stack */
  sdc_lock();
  FRESULT r = f_mkdir(SAVED_DIR);
  if(r == FR_OK || r == FR_EXIST) r = f_open(&f, path, FA_CREATE_NEW | FA_WRITE);
  /* grow the file to 880K without writing it (see the top of this file) */
  bool grown = r == FR_OK && f_lseek(&f, (FSIZE_t)ADF_BLOCKS * ADF_BLOCK) == FR_OK &&
               f_tell(&f) == (FSIZE_t)ADF_BLOCKS * ADF_BLOCK;
  sdc_unlock();
  if(r == FR_EXIST) {
    out(ctx, "ERROR: there is already a disk with that name\r\n");
    return;
  }
  if(r != FR_OK) {
    out(ctx, "ERROR: cannot create the file\r\n");
    return;
  }

  bool ok = grown;
  static uint8_t b[2 * ADF_BLOCK];

  /* boot block: "DOS\0" (OFS, no boot code: not bootable), checksum, root block number */
  memset(b, 0, sizeof(b));
  memcpy(b, "DOS", 4);
  put32(b + 8, ADF_ROOT);
  uint32_t sum = 0;
  for(int i = 0; i < 256; i++) {
    uint32_t v = get32(b + i * 4), s = sum + v;
    sum = s < sum ? s + 1 : s;  /* carry wraps round */
  }
  put32(b + 4, ~sum);
  ok = ok && write_at(&f, 0, b, 2 * ADF_BLOCK);

  /* root block: the volume name, an empty hash table, the bitmap's place, dates */
  uint32_t days = 0, mins = 0, ticks = 0;
  time_t now;
  if(mcu_hw_local_time(&now) && now > 252460800) {  /* AmigaDOS counts from 1978-01-01 */
    uint32_t s = (uint32_t)(now - 252460800);
    days = s / 86400; mins = s % 86400 / 60; ticks = s % 60 * 50;
  }
  memset(b, 0, ADF_BLOCK);
  put32(b + 0, 2);              /* T_HEADER */
  put32(b + 12, 72);            /* hash table size */
  put32(b + 78 * 4, 0xffffffff); /* bitmap valid */
  put32(b + 79 * 4, ADF_BITMAP);
  for(int at = 105; at <= 121; at += (at == 105 ? 13 : 3)) {  /* root altered, disk altered, created */
    put32(b + at * 4, days); put32(b + at * 4 + 4, mins); put32(b + at * 4 + 8, ticks);
  }
  b[432] = (uint8_t)len;
  memcpy(b + 433, args, len);
  put32(b + 127 * 4, 1);        /* ST_ROOT */
  block_checksum(b, 5);
  ok = ok && write_at(&f, ADF_ROOT, b, ADF_BLOCK);

  /* bitmap: bit n is block n + 2, set = free; all free except the root and the bitmap itself */
  memset(b, 0, ADF_BLOCK);
  for(int blk = 2; blk < ADF_BLOCKS; blk++) {
    if(blk == ADF_ROOT || blk == ADF_BITMAP) continue;
    int i = blk - 2;
    uint8_t *p = b + 4 + (i / 32) * 4;
    put32(p, get32(p) | 1u << (i % 32));
  }
  block_checksum(b, 0);
  ok = ok && write_at(&f, ADF_BITMAP, b, ADF_BLOCK);

  sdc_lock();
  ok = f_close(&f) == FR_OK && ok;
  if(!ok) f_unlink(path);  /* a card that is full, or a write that failed: leave nothing half made */
  sdc_unlock();

  if(ok) {
    char line[sizeof(path) + 16];
    snprintf(line, sizeof(line), "OK Saved/%.*s.adf\r\n", (int)len, args);
    out(ctx, line);
  } else {
    out(ctx, "ERROR: could not write the disk (card full?)\r\n");
  }
}
