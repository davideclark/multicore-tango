/* The master title list on the Tang's card (amiga-tango, 2026-12-07; docs/master-title-list-design-2026-12-07.md).
 *
 * One list per system, and the Pico is its only writer: every client (the web launcher, the phones, the screens)
 * reads the files by FTP and changes them only through these commands, so changes from several devices never collide.
 *
 *   Launcher/library/version.txt          "<version>" then "<section>/<letter> <version>" lines
 *   Launcher/library/changes.log          "<version> put|remove <section>/<letter> <entry>" lines (append only)
 *   Launcher/library/next.txt             "<section> <next free entry number>" lines (numbers are never reused)
 *   Launcher/library/<section>/<L>.txt    the titles: "<entry> TAB <rev> TAB <record: one line of JSON>" lines
 *   Launcher/library/media/<section>/<NN>/<entry>/   a title's pictures (NN = entry / 100); removed with the title
 *   Launcher/library/incoming/<file>      a record a client uploaded for "lib put"
 * Sections games, demos, utils, workbench; L is the title's folder (0, A..Z), "_" when it has none (Workbench).
 * A record is compact JSON (no spaces after ',' and ':'), UTF-8; rev is the version that last changed the title.
 *
 * Shell (telnet and the screens' Bluetooth link):
 *   lib version                              the letter files' versions, then "OK <version>"
 *   lib changes <since>                      the letter files changed after that version, then "OK <version>"
 *   lib newentry <section>                   "OK <n>": the next free number
 *   lib get <section>/<entry> <L>            the title's line, then "OK"
 *   lib put <section>/<entry> <L>|- <rev> <file>   takes incoming/<file> as the title's record ("-": a new title)
 *   lib remove <section>/<entry> <L> <rev>   takes the title out (and its pictures, pad mapping, favourite)
 *   lib system <file> <rev>                  takes incoming/<file> as system.json (machines, Kickstarts, WHDLoad);
 *                                            rev: version.txt's "system" line as the client read it (0: none yet);
 *                                            logged "<v> set system 0", so "lib changes" lists "system"
 *   lib read <file> <offset> <count>         a piece (at most 3072 bytes) of a file of the list, for the screens (no
 *                                            FTP over Bluetooth): "DATA <offset> <n> <crc32 hex> <base64>", "OK <size>"
 *   lib write <file> <offset> <base64>       at most 200 bytes into incoming/<file> (offset 0 starts it, else it must
 *                                            be the size so far), for a screen's "lib put": "OK <size>"
 * "lib acorn <the same>": the Acorn machines' list, Launcher/acorn, sections beeb, electron, atom, disks (multicore-tango,
 * docs/card-format-acorn.md). Without "acorn" everything is the Amiga's, as before.
 * put and remove answer "OK <version>", or "ERROR: CHANGED <rev>" when the title is not at the rev the client started
 * from (changed or removed on another device: the client reloads it), "ERROR: EXISTS <rev>" for a new title whose
 * number is taken.
 *
 * Safe writes: a letter file is copied line by line into <L>.txt.new (never held whole in memory; the card lock is
 * held only for each 4 KB piece, so the core's floppy reads are not held up), the change is logged, then the old file
 * is replaced (unlink, rename) and version.txt rewritten. lib_boot() finishes a replace a power cut interrupted (only
 * the .new is there: renamed), drops a half-written one (both there: the .new deleted), and brings version.txt up to
 * the log. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "lib.h"
#include "favs.h"
#include "sdc.h"

#define LIB_DIR       CARD_MOUNTPOINT "/Launcher/library"
#define ACORN_DIR     CARD_MOUNTPOINT "/Launcher/acorn"
#define PADMAP_DIR    CARD_MOUNTPOINT "/Launcher/padmaps"
#define PIECE         4096
#define LINE_MAX_     32768         /* one title's line; descriptions make some a few KB */
#define SMALL_MAX     8192          /* version.txt, next.txt */
#define MAX_KEYS      160           /* letter files: 4 sections x 28 letters */
#define PATH_MAX_     192

static const char *const sections[] = { "games", "demos", "utils", "workbench" };
static const char *const acorn_sections[] = { "beeb", "electron", "atom", "disks" };
static const char *const section_dirs[] = { "Games", "Demos", "Utils", "Workbench" };   /* where their disks are */
#define NSECTIONS 4                 /* in each list */

/* the lists: the Amiga's (plain "lib ..."), and the Acorns' ("lib acorn ...", multicore-tango docs/card-format-acorn.md) */
typedef struct {
  const char *dir, *version, *log, *next, *system;
  const char *const *sections;
  const char *names;                /* for "usage:" */
  const char *cmd;                  /* what follows "lib" */
} list_t;
#define LIST_FILES(d) d, d "/version.txt", d "/changes.log", d "/next.txt", d "/system.json"
static const list_t amiga_list = { LIST_FILES(LIB_DIR), sections, "games|demos|utils|workbench", "" };
static const list_t acorn_list = { LIST_FILES(ACORN_DIR), acorn_sections, "beeb|electron|atom|disks", "acorn " };

static SemaphoreHandle_t lock;      /* one change at a time (telnet and Bluetooth at once) */

/* where a "lib put" spends its time, on the Pico's console (2026-12-07: a put took 4.5 s, a tiny write 1.5 s) */
#if defined(PICO_RP2040) || defined(PICO_RP2350)
static TickType_t lib_t[7];
#define LIB_T(i) (lib_t[i] = xTaskGetTickCount())
#define LIB_T_REPORT(path)                                                                                              \
  printf("lib put %s: versions %lu ms, find %lu, write copy %lu, log %lu, replace %lu, version.txt %lu\r\n", path,     \
         (unsigned long)pdTICKS_TO_MS(lib_t[1] - lib_t[0]), (unsigned long)pdTICKS_TO_MS(lib_t[2] - lib_t[1]),          \
         (unsigned long)pdTICKS_TO_MS(lib_t[3] - lib_t[2]), (unsigned long)pdTICKS_TO_MS(lib_t[4] - lib_t[3]),          \
         (unsigned long)pdTICKS_TO_MS(lib_t[5] - lib_t[4]), (unsigned long)pdTICKS_TO_MS(lib_t[6] - lib_t[5]))
#else
#define LIB_T(i) ((void)0)
#define LIB_T_REPORT(path) ((void)0)
#endif

static void lib_lock(void) {
  if(!lock) {
    vTaskSuspendAll();
    if(!lock) lock = xSemaphoreCreateMutex();
    xTaskResumeAll();
  }
  xSemaphoreTake(lock, portMAX_DELAY);
}
static void lib_unlock(void) { xSemaphoreGive(lock); }

static int section_index(const list_t *t, const char *s, size_t len) {
  for(int i = 0; i < NSECTIONS; i++)
    if(strlen(t->sections[i]) == len && !strncmp(s, t->sections[i], len)) return i;
  return -1;
}

static bool good_letter(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '_'; }

/* "<section>/<entry>" -> section index and entry; false if malformed */
static bool parse_title(const list_t *t, const char *s, int *sec, unsigned long *entry) {
  const char *slash = strchr(s, '/');
  if(!slash || (*sec = section_index(t, s, (size_t)(slash - s))) < 0) return false;
  const char *d = slash + 1;
  if(!*d || strlen(d) > 6) return false;
  for(const char *c = d; *c; c++)
    if(*c < '0' || *c > '9') return false;
  *entry = strtoul(d, NULL, 10);
  return true;
}

static bool parse_letter(const char *s, char *l) {
  if(strlen(s) != 1 || !good_letter((char)toupper((unsigned char)s[0]))) return false;
  *l = (char)toupper((unsigned char)s[0]);
  return true;
}

static void letter_path(const list_t *t, char *p, size_t n, int sec, char l) { snprintf(p, n, "%s/%s/%c.txt", t->dir, t->sections[sec], l); }

/* ---- small whole files ---- */

/* the whole file into a new buffer (NUL-terminated); NULL if out of memory or unreadable; *res FR_NO_FILE if absent */
static char *read_small(const char *path, FRESULT *res) {
  char *t = pvPortMalloc(SMALL_MAX + 1);
  if(!t) { *res = FR_NOT_ENOUGH_CORE; return NULL; }
  FIL f;
  UINT got = 0;
  sdc_lock_read();
  FRESULT r = f_open(&f, path, FA_READ);
  if(r == FR_OK) {
    r = f_read(&f, t, SMALL_MAX, &got);
    f_close(&f);
  }
  sdc_unlock();
  if(r == FR_NO_PATH) r = FR_NO_FILE;
  *res = r;
  if(r != FR_OK) { vPortFree(t); return NULL; }
  t[got] = '\0';
  return t;
}

/* writes path.new, then replaces path with it */
static FRESULT replace_small(const char *path, const char *text, size_t len) {
  char tmp[PATH_MAX_];
  snprintf(tmp, sizeof(tmp), "%s.new", path);
  FIL f;
  UINT done = 0;
  sdc_lock();
  FRESULT r = f_open(&f, tmp, FA_CREATE_ALWAYS | FA_WRITE);
  if(r == FR_OK) {
    r = f_write(&f, text, (UINT)len, &done);
    FRESULT c = f_close(&f);
    if(r == FR_OK && done != len) r = FR_DISK_ERR;
    if(r == FR_OK) r = c;
  }
  if(r == FR_OK) {
    FRESULT u = f_unlink(path);
    r = (u == FR_OK || u == FR_NO_FILE) ? f_rename(tmp, path) : u;
  }
  if(r != FR_OK) f_unlink(tmp);
  sdc_unlock();
  return r;
}

/* ---- versions ---- */

typedef struct { char key[16]; unsigned long v; } keyver_t;
typedef struct { unsigned long version; int n; keyver_t k[MAX_KEYS]; } versions_t;

static void keys_set(versions_t *vs, const char *key, unsigned long v) {
  for(int i = 0; i < vs->n; i++)
    if(!strcmp(vs->k[i].key, key)) { vs->k[i].v = v; return; }
  if(vs->n < MAX_KEYS) {
    snprintf(vs->k[vs->n].key, sizeof(vs->k[0].key), "%s", key);
    vs->k[vs->n++].v = v;
  }
}

static FRESULT versions_read(const list_t *list, versions_t *vs) {
  FRESULT r;
  char *t = read_small(list->version, &r);
  vs->version = 0;
  vs->n = 0;
  if(!t) return r;
  bool first = true;
  for(char *l = strtok(t, "\r\n"); l; l = strtok(NULL, "\r\n")) {
    char key[16];
    unsigned long v;
    if(first) { vs->version = strtoul(l, NULL, 10); first = false; }
    else if(sscanf(l, "%15s %lu", key, &v) == 2) keys_set(vs, key, v);
  }
  vPortFree(t);
  return FR_OK;
}

static FRESULT versions_write(const list_t *list, const versions_t *vs) {
  char *t = pvPortMalloc(SMALL_MAX);
  if(!t) return FR_NOT_ENOUGH_CORE;
  size_t len = (size_t)snprintf(t, SMALL_MAX, "%lu\n", vs->version);
  for(int i = 0; i < vs->n && len < SMALL_MAX - 32; i++)
    len += (size_t)snprintf(t + len, SMALL_MAX - len, "%s %lu\n", vs->k[i].key, vs->k[i].v);
  FRESULT r = replace_small(list->version, t, len);
  vPortFree(t);
  return r;
}

/* ---- big files, line by line ---- */

typedef int (*line_fn)(void *ctx, char *line, size_t len);   /* 0 go on, 1 stop */

/* calls fn for each line of path (without its line end); buf holds LINE_MAX_ + 1. FR_NO_FILE if there is none,
   FR_INT_ERR for a line longer than LINE_MAX_ */
static FRESULT each_line(const char *path, char *buf, line_fn fn, void *ctx) {
  FIL f;
  sdc_lock_read();
  FRESULT r = f_open(&f, path, FA_READ);
  sdc_unlock();
  if(r == FR_NO_PATH) r = FR_NO_FILE;
  if(r != FR_OK) return r;
  size_t have = 0;
  bool eof = false;
  int stop = 0;
  while(!stop) {
    if(!eof) {
      UINT want = (UINT)(LINE_MAX_ - have), got = 0;
      if(want > PIECE) want = PIECE;
      sdc_lock_read();
      r = f_read(&f, buf + have, want, &got);
      sdc_unlock();
      if(r != FR_OK) break;
      if(got < want) eof = true;
      have += got;
    }
    size_t start = 0;
    for(;;) {
      char *nl = memchr(buf + start, '\n', have - start);
      if(!nl) break;
      size_t len = (size_t)(nl - (buf + start));
      *nl = '\0';
      if(len && buf[start + len - 1] == '\r') buf[start + --len] = '\0';
      stop = fn(ctx, buf + start, len);
      start = (size_t)(nl - buf) + 1;
      if(stop) break;
    }
    memmove(buf, buf + start, have - start);
    have -= start;
    if(stop) break;
    if(eof) {
      if(have) {                                   /* a last line without a line end */
        buf[have] = '\0';
        if(buf[have - 1] == '\r') buf[--have] = '\0';
        fn(ctx, buf, have);
      }
      break;
    }
    if(have == LINE_MAX_) { r = FR_INT_ERR; break; }
  }
  sdc_lock_read();
  f_close(&f);
  sdc_unlock();
  return r;
}

typedef struct { FIL f; char *buf; size_t n; FRESULT r; } writer_t;

static FRESULT w_open(writer_t *w, const char *path) {
  w->n = 0;
  w->buf = pvPortMalloc(PIECE);
  if(!w->buf) return w->r = FR_NOT_ENOUGH_CORE;
  sdc_lock();
  w->r = f_open(&w->f, path, FA_CREATE_ALWAYS | FA_WRITE);
  sdc_unlock();
  if(w->r != FR_OK) { vPortFree(w->buf); w->buf = NULL; }
  return w->r;
}
static void w_flush(writer_t *w) {
  if(w->r == FR_OK && w->n) {
    UINT done = 0;
    sdc_lock();
    w->r = f_write(&w->f, w->buf, (UINT)w->n, &done);
    sdc_unlock();
    if(w->r == FR_OK && done != w->n) w->r = FR_DISK_ERR;
  }
  w->n = 0;
}
static void w_put(writer_t *w, const char *s, size_t len) {
  while(len && w->r == FR_OK) {
    size_t k = PIECE - w->n;
    if(k > len) k = len;
    memcpy(w->buf + w->n, s, k);
    w->n += k;
    s += k;
    len -= k;
    if(w->n == PIECE) w_flush(w);
  }
}
static FRESULT w_close(writer_t *w) {
  w_flush(w);
  sdc_lock();
  FRESULT c = f_close(&w->f);
  sdc_unlock();
  vPortFree(w->buf);
  w->buf = NULL;
  if(w->r == FR_OK) w->r = c;
  return w->r;
}

/* "<entry> TAB <rev> TAB ..." */
static bool line_entry(const char *line, unsigned long *entry, unsigned long *rev) {
  char *end;
  if(!isdigit((unsigned char)line[0])) return false;
  *entry = strtoul(line, &end, 10);
  if(*end != '\t' || !isdigit((unsigned char)end[1])) return false;
  *rev = strtoul(end + 1, &end, 10);
  return *end == '\t';
}

/* finding a title in a letter file */
typedef struct { unsigned long entry, rev; bool found; lib_out_fn out; void *ctx; } find_t;
static int find_line(void *ctx, char *line, size_t len) {
  (void)len;
  find_t *c = ctx;
  unsigned long e, rev;
  if(!line_entry(line, &e, &rev) || e != c->entry) return 0;
  c->found = true;
  c->rev = rev;
  if(c->out) { c->out(c->ctx, line); c->out(c->ctx, "\r\n"); }
  return 1;
}

/* copying a letter file with one title replaced (repl), or left out (repl NULL) */
typedef struct { writer_t *w; unsigned long entry; const char *repl; bool found; } rewrite_t;
static int rewrite_line(void *ctx, char *line, size_t len) {
  rewrite_t *c = ctx;
  unsigned long e, rev;
  if(line_entry(line, &e, &rev) && e == c->entry) {
    if(c->repl && !c->found) { w_put(c->w, c->repl, strlen(c->repl)); w_put(c->w, "\n", 1); }
    c->found = true;                     /* a second line for the same title (never written so) is dropped */
    return 0;
  }
  if(len) { w_put(c->w, line, len); w_put(c->w, "\n", 1); }
  return c->w->r != FR_OK;
}

/* path -> path.new with the title replaced (added at the end if it was not there and add is set) or left out */
static FRESULT rewrite(const char *path, char *buf, unsigned long entry, const char *repl, bool add) {
  char tmp[PATH_MAX_];
  snprintf(tmp, sizeof(tmp), "%s.new", path);
  writer_t w;
  FRESULT r = w_open(&w, tmp);
  if(r != FR_OK) return r;
  rewrite_t c = { &w, entry, repl, false };
  r = each_line(path, buf, rewrite_line, &c);
  if(r == FR_NO_FILE) r = FR_OK;
  if(r == FR_OK && !c.found && repl && add) { w_put(&w, repl, strlen(repl)); w_put(&w, "\n", 1); }
  FRESULT wr = w_close(&w);
  if(r == FR_OK) r = wr;
  if(r != FR_OK) { sdc_lock(); f_unlink(tmp); sdc_unlock(); }
  return r;
}

static FRESULT commit(const char *path) {
  char tmp[PATH_MAX_];
  snprintf(tmp, sizeof(tmp), "%s.new", path);
  sdc_lock();
  FRESULT u = f_unlink(path);
  FRESULT r = (u == FR_OK || u == FR_NO_FILE) ? f_rename(tmp, path) : u;
  sdc_unlock();
  return r;
}

static void drop_new(const char *path) {
  char tmp[PATH_MAX_];
  snprintf(tmp, sizeof(tmp), "%s.new", path);
  sdc_lock();
  f_unlink(tmp);
  sdc_unlock();
}

static FRESULT log_append(const list_t *t, const char *text) {
  FIL f;
  UINT done = 0;
  sdc_lock();
  FRESULT r = f_open(&f, t->log, FA_OPEN_APPEND | FA_WRITE);
  if(r == FR_OK) {
    r = f_write(&f, text, (UINT)strlen(text), &done);
    FRESULT c = f_close(&f);
    if(r == FR_OK && done != strlen(text)) r = FR_DISK_ERR;
    if(r == FR_OK) r = c;
  }
  sdc_unlock();
  return r;
}

/* deletes a folder and everything in it (a title's pictures: a few files, one level of sub-folder) */
static void remove_tree(char *path, size_t cap, int depth) {
  DIR d;
  FILINFO fi;
  size_t len = strlen(path);
  sdc_lock();
  FRESULT r = f_opendir(&d, path);
  sdc_unlock();
  if(r != FR_OK) return;
  for(;;) {
    sdc_lock();
    r = f_readdir(&d, &fi);
    sdc_unlock();
    if(r != FR_OK || !fi.fname[0]) break;
    if(len + 1 + strlen(fi.fname) + 1 > cap) continue;
    snprintf(path + len, cap - len, "/%s", fi.fname);
    if(fi.fattrib & AM_DIR) {
      if(depth < 3) remove_tree(path, cap, depth + 1);
    } else {
      sdc_lock();
      f_unlink(path);
      sdc_unlock();
    }
    path[len] = '\0';
  }
  sdc_lock();
  f_closedir(&d);
  f_unlink(path);
  sdc_unlock();
}

static void no_out(void *ctx, const char *s) { (void)ctx; (void)s; }

/* ---- the commands ---- */

static void say(lib_out_fn out, void *ctx, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#include <stdarg.h>
static void say(lib_out_fn out, void *ctx, const char *fmt, ...) {
  char line[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  out(ctx, line);
}

static void cmd_version(const list_t *t, lib_out_fn out, void *ctx) {
  versions_t *vs = pvPortMalloc(sizeof(versions_t));
  if(!vs) { out(ctx, "ERROR: out of memory\r\n"); return; }
  FRESULT r = versions_read(t, vs);
  if(r == FR_NO_FILE) say(out, ctx, "ERROR: no title list on the card (%s)\r\n", t->dir);
  else if(r != FR_OK) say(out, ctx, "ERROR: cannot read %s (%d)\r\n", t->version, (int)r);
  else {
    for(int i = 0; i < vs->n; i++) say(out, ctx, "%s %lu\r\n", vs->k[i].key, vs->k[i].v);
    say(out, ctx, "OK %lu\r\n", vs->version);
  }
  vPortFree(vs);
}

typedef struct { unsigned long since; versions_t *seen; } changes_t;
static int changes_line(void *ctx, char *line, size_t len) {
  (void)len;
  changes_t *c = ctx;
  unsigned long v, e;
  char op[8], key[16];
  if(sscanf(line, "%lu %7s %15s %lu", &v, op, key, &e) == 4 && v > c->since) keys_set(c->seen, key, v);
  return 0;
}

static void cmd_changes(const list_t *t, const char *arg, lib_out_fn out, void *ctx) {
  char *end;
  unsigned long since = strtoul(arg, &end, 10);
  if(end == arg) { out(ctx, "usage: lib changes <version>\r\n"); return; }
  versions_t *vs = pvPortMalloc(sizeof(versions_t)), *seen = pvPortMalloc(sizeof(versions_t));
  char *buf = pvPortMalloc(LINE_MAX_ + 1);
  if(!vs || !seen || !buf) { out(ctx, "ERROR: out of memory\r\n"); goto done; }
  FRESULT r = versions_read(t, vs);
  if(r != FR_OK) { say(out, ctx, "ERROR: cannot read %s (%d)\r\n", t->version, (int)r); goto done; }
  seen->n = 0;
  changes_t c = { since, seen };
  r = each_line(t->log, buf, changes_line, &c);
  if(r != FR_OK && r != FR_NO_FILE) { say(out, ctx, "ERROR: cannot read %s (%d)\r\n", t->log, (int)r); goto done; }
  for(int i = 0; i < seen->n; i++) say(out, ctx, "%s\r\n", seen->k[i].key);
  say(out, ctx, "OK %lu\r\n", vs->version);
done:
  if(vs) vPortFree(vs);
  if(seen) vPortFree(seen);
  if(buf) vPortFree(buf);
}

static void cmd_newentry(const list_t *list, const char *arg, lib_out_fn out, void *ctx) {
  char name[16];
  if(sscanf(arg, "%15s", name) != 1 || section_index(list, name, strlen(name)) < 0) {
    say(out, ctx, "usage: lib %snewentry %s\r\n", list->cmd, list->names);
    return;
  }
  FRESULT r;
  char *t = read_small(list->next, &r);
  if(!t) { say(out, ctx, "ERROR: cannot read %s (%d)\r\n", list->next, (int)r); return; }
  char *nt = pvPortMalloc(SMALL_MAX);
  if(!nt) { vPortFree(t); out(ctx, "ERROR: out of memory\r\n"); return; }
  size_t len = 0;
  unsigned long given = 0;
  for(char *l = strtok(t, "\r\n"); l; l = strtok(NULL, "\r\n")) {
    char s[16];
    unsigned long n;
    if(sscanf(l, "%15s %lu", s, &n) != 2) continue;
    if(!strcmp(s, name)) { given = n; n++; }
    len += (size_t)snprintf(nt + len, SMALL_MAX - len, "%s %lu\n", s, n);
  }
  vPortFree(t);
  LIB_T(0);
  r = given ? replace_small(list->next, nt, len) : FR_OK;
  LIB_T(1);
#if defined(PICO_RP2040) || defined(PICO_RP2350)
  printf("lib newentry: next.txt replaced in %lu ms\r\n", (unsigned long)pdTICKS_TO_MS(lib_t[1] - lib_t[0]));
#endif
  vPortFree(nt);
  if(!given) say(out, ctx, "ERROR: %s is not in %s\r\n", name, list->next);
  else if(r != FR_OK) say(out, ctx, "ERROR: cannot write %s (%d)\r\n", list->next, (int)r);
  else say(out, ctx, "OK %lu\r\n", given);
}

static void cmd_get(const list_t *t, const char *arg, lib_out_fn out, void *ctx) {
  char title[24], ls[4], l;
  int sec;
  unsigned long entry;
  if(sscanf(arg, "%23s %3s", title, ls) != 2 || !parse_title(t, title, &sec, &entry) || !parse_letter(ls, &l)) {
    out(ctx, "usage: lib get <section>/<number> <letter>\r\n");
    return;
  }
  char *buf = pvPortMalloc(LINE_MAX_ + 1);
  if(!buf) { out(ctx, "ERROR: out of memory\r\n"); return; }
  char path[PATH_MAX_];
  letter_path(t, path, sizeof(path), sec, l);
  find_t c = { entry, 0, false, out, ctx };
  FRESULT r = each_line(path, buf, find_line, &c);
  vPortFree(buf);
  if(r != FR_OK && r != FR_NO_FILE) say(out, ctx, "ERROR: cannot read %s (%d)\r\n", path, (int)r);
  else if(!c.found) out(ctx, "ERROR: not found\r\n");
  else out(ctx, "OK\r\n");
}

/* the record's folder, as a letter file name; 0 if it has none that fits */
static char record_letter(const char *rec) {
  const char *f = strstr(rec, "\"folder\":\"");
  if(!f) return 0;
  f += 10;
  if(*f == '"') return '_';
  char l = (char)toupper((unsigned char)f[0]);
  return (f[1] == '"' && good_letter(l) && l != '_') ? l : 0;
}

static bool record_entry_is(const char *rec, unsigned long entry) {
  const char *e = strstr(rec, "\"entry\":");
  if(!e) return false;
  char *end;
  unsigned long n = strtoul(e + 8, &end, 10);
  return end != e + 8 && n == entry && !isdigit((unsigned char)*end);
}

/* "put": the record in incoming/<file>, at the rev the client started from (old letter '-': a new title) */
static void cmd_put(const list_t *t, const char *arg, lib_out_fn out, void *ctx) {
  char title[24], ls[4], file[48], l_old = '-';
  unsigned long rev, entry;
  int sec;
  if(sscanf(arg, "%23s %3s %lu %47s", title, ls, &rev, file) != 4 || !parse_title(t, title, &sec, &entry) ||
     (strcmp(ls, "-") && !parse_letter(ls, &l_old)) || strchr(file, '/') || strchr(file, '\\') || file[0] == '.') {
    out(ctx, "usage: lib put <section>/<number> <letter>|- <rev> <file in incoming/>\r\n");
    return;
  }
  char inpath[PATH_MAX_];
  snprintf(inpath, sizeof(inpath), "%s/incoming/%s", t->dir, file);
  bool took = false;                    /* read: deleted at the end, taken or refused (a client uploads afresh) */
  char *buf = pvPortMalloc(LINE_MAX_ + 1), *line = pvPortMalloc(LINE_MAX_ + 1);
  versions_t *vs = pvPortMalloc(sizeof(versions_t));
  if(!buf || !line || !vs) { out(ctx, "ERROR: out of memory\r\n"); goto free_all; }

  /* the record: one line of JSON */
  FIL f;
  UINT got = 0;
  size_t room = LINE_MAX_ - 32;
  sdc_lock();
  FRESULT r = f_open(&f, inpath, FA_READ);
  if(r == FR_OK) {
    r = f_read(&f, buf, (UINT)room, &got);
    f_close(&f);
  }
  sdc_unlock();
  if(r != FR_OK) { say(out, ctx, "ERROR: cannot read incoming/%s (%d)\r\n", file, (int)r); goto free_all; }
  took = true;
  if(got == room) { out(ctx, "ERROR: the record is too long\r\n"); goto free_all; }
  while(got && (buf[got - 1] == '\n' || buf[got - 1] == '\r' || buf[got - 1] == ' ')) got--;
  buf[got] = '\0';
  if(got < 2 || buf[0] != '{' || buf[got - 1] != '}' || strpbrk(buf, "\r\n\t") || !strstr(buf, "\"title\":\"")) {
    out(ctx, "ERROR: the record must be one line of compact JSON with a title\r\n");
    goto free_all;
  }
  if(!record_entry_is(buf, entry)) { out(ctx, "ERROR: the record's \"entry\" is not that number\r\n"); goto free_all; }
  char l_new = record_letter(buf);
  if(!l_new) { out(ctx, "ERROR: the record needs a \"folder\" (0, A..Z, or empty)\r\n"); goto free_all; }

  LIB_T(0);
  lib_lock();
  r = versions_read(t, vs);
  if(r != FR_OK) {
    lib_unlock();
    say(out, ctx, "ERROR: cannot read %s (%d)\r\n", t->version, (int)r);
    goto free_all;
  }
  LIB_T(1);
  char p_old[PATH_MAX_], p_new[PATH_MAX_];
  letter_path(t, p_new, sizeof(p_new), sec, l_new);
  letter_path(t, p_old, sizeof(p_old), sec, l_old == '-' ? l_new : l_old);
  {
    /* line: "<entry>\t<rev>\t<record>"; buf is then free for scanning the title as it is now */
    unsigned long v = vs->version + 1;
    int n = snprintf(line, LINE_MAX_ + 1, "%lu\t%lu\t%s", entry, v, buf);
    if(n < 0 || n > LINE_MAX_) { lib_unlock(); out(ctx, "ERROR: the record is too long\r\n"); goto free_all; }
    find_t c = { entry, 0, false, NULL, NULL };
    r = each_line(p_old, buf, find_line, &c);
    if(r != FR_OK && r != FR_NO_FILE) {
      lib_unlock();
      say(out, ctx, "ERROR: cannot read %s (%d)\r\n", p_old, (int)r);
      goto free_all;
    }
    if(l_old == '-' && c.found) { lib_unlock(); say(out, ctx, "ERROR: EXISTS %lu\r\n", c.rev); goto free_all; }
    if(l_old != '-' && (!c.found || c.rev != rev)) {
      lib_unlock();
      say(out, ctx, "ERROR: CHANGED %lu\r\n", c.found ? c.rev : 0);
      goto free_all;
    }
    bool moved = l_old != '-' && l_old != l_new;
    LIB_T(2);
    sdc_lock();
    char dir[PATH_MAX_];
    snprintf(dir, sizeof(dir), "%s/%s", t->dir, t->sections[sec]);
    f_mkdir(dir);
    sdc_unlock();
    r = rewrite(p_new, buf, entry, line, true);
    if(r == FR_OK && moved) {
      r = rewrite(p_old, buf, entry, NULL, false);
      if(r != FR_OK) drop_new(p_new);
    }
    if(r != FR_OK) { lib_unlock(); say(out, ctx, "ERROR: cannot write %s (%d)\r\n", p_new, (int)r); goto free_all; }
    LIB_T(3);
    char logl[96];
    int ll = snprintf(logl, sizeof(logl), "%lu put %s/%c %lu\n", v, t->sections[sec], l_new, entry);
    if(moved) snprintf(logl + ll, sizeof(logl) - (size_t)ll, "%lu put %s/%c %lu\n", v, t->sections[sec], l_old, entry);
    r = log_append(t, logl);
    if(r != FR_OK) {
      drop_new(p_new);
      if(moved) drop_new(p_old);
      lib_unlock();
      say(out, ctx, "ERROR: cannot write %s (%d)\r\n", t->log, (int)r);
      goto free_all;
    }
    LIB_T(4);
    r = commit(p_new);
    if(r == FR_OK && moved) r = commit(p_old);
    LIB_T(5);
    char key[16];
    vs->version = v;
    snprintf(key, sizeof(key), "%s/%c", t->sections[sec], l_new);
    keys_set(vs, key, v);
    if(moved) { snprintf(key, sizeof(key), "%s/%c", t->sections[sec], l_old); keys_set(vs, key, v); }
    FRESULT rv = versions_write(t, vs);
    lib_unlock();
    LIB_T(6);
    LIB_T_REPORT(p_new);
    if(r != FR_OK || rv != FR_OK) say(out, ctx, "ERROR: cannot replace %s (%d, %d)\r\n", p_new, (int)r, (int)rv);
    else say(out, ctx, "OK %lu\r\n", v);
  }
free_all:
  if(took) {
    sdc_lock();
    f_unlink(inpath);
    sdc_unlock();
  }
  if(buf) vPortFree(buf);
  if(line) vPortFree(line);
  if(vs) vPortFree(vs);
}

/* "system": incoming/<file> becomes system.json (the machines, Kickstarts, WHDLoad set-up; 2026-12-08), at the version
   of it the client started from: version.txt's "system" line, 0 if it was never changed through here. Logged as
   "<v> set system 0", so a client's "lib changes" lists "system" and it reads the file again. */
static void cmd_system(const list_t *t, const char *arg, lib_out_fn out, void *ctx) {
  char file[48];
  unsigned long rev;
  if(sscanf(arg, "%47s %lu", file, &rev) != 2 || strchr(file, '/') || strchr(file, '\\') || file[0] == '.') {
    out(ctx, "usage: lib system <file in incoming/> <rev>\r\n");
    return;
  }
  char inpath[PATH_MAX_];
  snprintf(inpath, sizeof(inpath), "%s/incoming/%s", t->dir, file);
  FRESULT r;
  char *text = read_small(inpath, &r);
  versions_t *vs = pvPortMalloc(sizeof(versions_t));
  if(!text) { say(out, ctx, "ERROR: cannot read incoming/%s (%d)\r\n", file, (int)r); goto free_all; }
  if(!vs) { out(ctx, "ERROR: out of memory\r\n"); goto free_all; }
  size_t len = strlen(text);
  if(len >= SMALL_MAX) { out(ctx, "ERROR: system.json is too long\r\n"); goto free_all; }
  while(len && (text[len - 1] == '\n' || text[len - 1] == '\r' || text[len - 1] == ' ')) len--;
  if(len < 2 || text[0] != '{' || text[len - 1] != '}' || !strstr(text, "\"format\"")) {
    out(ctx, "ERROR: system.json must be a JSON object with a \"format\"\r\n");
    goto free_all;
  }
  text[len++] = '\n';
  lib_lock();
  r = versions_read(t, vs);
  if(r != FR_OK) { lib_unlock(); say(out, ctx, "ERROR: cannot read %s (%d)\r\n", t->version, (int)r); goto free_all; }
  unsigned long now = 0;
  for(int i = 0; i < vs->n; i++)
    if(!strcmp(vs->k[i].key, "system")) now = vs->k[i].v;
  if(now != rev) { lib_unlock(); say(out, ctx, "ERROR: CHANGED %lu\r\n", now); goto free_all; }
  unsigned long v = vs->version + 1;
  char tmp[PATH_MAX_];
  snprintf(tmp, sizeof(tmp), "%s.new", t->system);
  FIL f;
  UINT done = 0;
  sdc_lock();
  r = f_open(&f, tmp, FA_CREATE_ALWAYS | FA_WRITE);
  if(r == FR_OK) {
    r = f_write(&f, text, (UINT)len, &done);
    FRESULT c = f_close(&f);
    if(r == FR_OK && done != len) r = FR_DISK_ERR;
    if(r == FR_OK) r = c;
  }
  if(r != FR_OK) f_unlink(tmp);
  sdc_unlock();
  if(r != FR_OK) { lib_unlock(); say(out, ctx, "ERROR: cannot write %s (%d)\r\n", tmp, (int)r); goto free_all; }
  char logl[48];
  snprintf(logl, sizeof(logl), "%lu set system 0\n", v);
  r = log_append(t, logl);
  if(r != FR_OK) {
    drop_new(t->system);
    lib_unlock();
    say(out, ctx, "ERROR: cannot write %s (%d)\r\n", t->log, (int)r);
    goto free_all;
  }
  r = commit(t->system);
  vs->version = v;
  keys_set(vs, "system", v);
  FRESULT rv = versions_write(t, vs);
  lib_unlock();
  if(r != FR_OK || rv != FR_OK) say(out, ctx, "ERROR: cannot replace system.json (%d, %d)\r\n", (int)r, (int)rv);
  else say(out, ctx, "OK %lu\r\n", v);
free_all:
  if(text) {
    vPortFree(text);
    sdc_lock();
    f_unlink(inpath);
    sdc_unlock();
  }
  if(vs) vPortFree(vs);
}

static void cmd_remove(const list_t *t, const char *arg, lib_out_fn out, void *ctx) {
  char title[24], ls[4], l;
  unsigned long rev, entry;
  int sec;
  if(sscanf(arg, "%23s %3s %lu", title, ls, &rev) != 3 || !parse_title(t, title, &sec, &entry) || !parse_letter(ls, &l)) {
    out(ctx, "usage: lib remove <section>/<number> <letter> <rev>\r\n");
    return;
  }
  char *buf = pvPortMalloc(LINE_MAX_ + 1);
  versions_t *vs = pvPortMalloc(sizeof(versions_t));
  if(!buf || !vs) { out(ctx, "ERROR: out of memory\r\n"); goto free_all; }
  char path[PATH_MAX_];
  letter_path(t, path, sizeof(path), sec, l);
  lib_lock();
  FRESULT r = versions_read(t, vs);
  if(r != FR_OK) { lib_unlock(); say(out, ctx, "ERROR: cannot read %s (%d)\r\n", t->version, (int)r); goto free_all; }
  find_t c = { entry, 0, false, NULL, NULL };
  r = each_line(path, buf, find_line, &c);
  if(r != FR_OK && r != FR_NO_FILE) {
    lib_unlock();
    say(out, ctx, "ERROR: cannot read %s (%d)\r\n", path, (int)r);
    goto free_all;
  }
  if(!c.found || c.rev != rev) { lib_unlock(); say(out, ctx, "ERROR: CHANGED %lu\r\n", c.found ? c.rev : 0); goto free_all; }
  unsigned long v = vs->version + 1;
  r = rewrite(path, buf, entry, NULL, false);
  if(r != FR_OK) { lib_unlock(); say(out, ctx, "ERROR: cannot write %s (%d)\r\n", path, (int)r); goto free_all; }
  char logl[64];
  snprintf(logl, sizeof(logl), "%lu remove %s/%c %lu\n", v, t->sections[sec], l, entry);
  r = log_append(t, logl);
  if(r != FR_OK) {
    drop_new(path);
    lib_unlock();
    say(out, ctx, "ERROR: cannot write %s (%d)\r\n", t->log, (int)r);
    goto free_all;
  }
  r = commit(path);
  char key[16];
  vs->version = v;
  snprintf(key, sizeof(key), "%s/%c", t->sections[sec], l);
  keys_set(vs, key, v);
  FRESULT rv = versions_write(t, vs);
  lib_unlock();
  /* what belonged to it: its pictures, its pad mapping, its favourite */
  char media[PATH_MAX_];
  snprintf(media, sizeof(media), "%s/media/%s/%02lu/%lu", t->dir, t->sections[sec], entry / 100, entry);
  remove_tree(media, sizeof(media), 0);
  if(t == &amiga_list) {             /* an Acorn title's mapping is in its record */
  char pm[PATH_MAX_];
  snprintf(pm, sizeof(pm), PADMAP_DIR "/%s-%lu.txt", t->sections[sec], entry);
  sdc_lock();
  f_unlink(pm);
  sdc_unlock();
  }
  char fav[40];
  snprintf(fav, sizeof(fav), " %sremove %s/%lu", t->cmd, t->sections[sec], entry);
  favs_command(fav, no_out, NULL);
  if(r != FR_OK || rv != FR_OK) say(out, ctx, "ERROR: cannot replace %s (%d, %d)\r\n", path, (int)r, (int)rv);
  else say(out, ctx, "OK %lu\r\n", v);
free_all:
  if(buf) vPortFree(buf);
  if(vs) vPortFree(vs);
}

/* ---- reading and writing files over the shell (the screens: no FTP over Bluetooth) ---- */

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_encode(const uint8_t *in, size_t n, char *out) {
  size_t o = 0;
  for(size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    out[o++] = B64[v >> 18 & 63];
    out[o++] = B64[v >> 12 & 63];
    out[o++] = i + 1 < n ? B64[v >> 6 & 63] : '=';
    out[o++] = i + 2 < n ? B64[v & 63] : '=';
  }
  out[o] = '\0';
  return o;
}

/* the bytes, or -1 if it is not base64 or does not fit */
static int b64_decode(const char *in, uint8_t *out, size_t cap) {
  size_t o = 0;
  uint32_t v = 0;
  int bits = 0;
  for(; *in && *in != '=' && *in != '\r' && *in != '\n' && *in != ' '; in++) {
    const char *p = strchr(B64, *in);
    if(!p) return -1;
    v = v << 6 | (uint32_t)(p - B64);
    bits += 6;
    if(bits >= 8) {
      bits -= 8;
      if(o >= cap) return -1;
      out[o++] = (uint8_t)(v >> bits);
    }
  }
  return (int)o;
}

static uint32_t crc32_of(const uint8_t *d, size_t n) {
  uint32_t c = 0xffffffffu;
  for(size_t i = 0; i < n; i++) {
    c ^= d[i];
    for(int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
  }
  return ~c;
}

/* a path inside the list: letters, digits, . _ - and /, no "..", not absolute */
static bool good_rel(const char *p) {
  if(!*p || *p == '/' || strstr(p, "..") || strlen(p) > 100) return false;
  for(; *p; p++)
    if(!isalnum((unsigned char)*p) && !strchr("._-/", *p)) return false;
  return true;
}

#define READ_MAX 3072

static void cmd_read(const list_t *t, const char *arg, lib_out_fn out, void *ctx) {
  char rel[104];
  unsigned long off, count;
  if(sscanf(arg, "%103s %lu %lu", rel, &off, &count) != 3 || !good_rel(rel)) {
    out(ctx, "usage: lib read <file in the list> <offset> <count>\r\n");
    return;
  }
  if(count > READ_MAX) count = READ_MAX;
  char path[PATH_MAX_];
  snprintf(path, sizeof(path), "%s/%s", t->dir, rel);
  uint8_t *data = pvPortMalloc(READ_MAX);
  char *line = pvPortMalloc(READ_MAX * 4 / 3 + 64);
  FIL f;
  UINT got = 0;
  unsigned long size = 0;
  FRESULT r;
  if(!data || !line) { out(ctx, "ERROR: out of memory\r\n"); goto done; }
  sdc_lock_read();
  r = f_open(&f, path, FA_READ);
  if(r == FR_OK) {
    size = (unsigned long)f_size(&f);
    if(off < size) {
      r = f_lseek(&f, off);
      if(r == FR_OK) r = f_read(&f, data, (UINT)count, &got);
    }
    f_close(&f);
  }
  sdc_unlock();
  if(r == FR_NO_FILE || r == FR_NO_PATH) { out(ctx, "ERROR: no such file\r\n"); goto done; }
  if(r != FR_OK) { say(out, ctx, "ERROR: cannot read %s (%d)\r\n", rel, (int)r); goto done; }
  if(got) {
    int n = snprintf(line, 64, "DATA %lu %u %08lx ", off, (unsigned)got, (unsigned long)crc32_of(data, got));
    b64_encode(data, got, line + n);
    out(ctx, line);
    out(ctx, "\r\n");
  }
  say(out, ctx, "OK %lu\r\n", size);
done:
  if(data) vPortFree(data);
  if(line) vPortFree(line);
}

static void cmd_write(const list_t *t, const char *arg, lib_out_fn out, void *ctx) {
  char file[48];
  unsigned long off;
  int skip = 0;
  if(sscanf(arg, "%47s %lu %n", file, &off, &skip) < 2 || strchr(file, '/') || file[0] == '.' || !good_rel(file)) {
    out(ctx, "usage: lib write <file in incoming/> <offset> <base64>\r\n");
    return;
  }
  uint8_t data[200];
  int n = skip ? b64_decode(arg + skip, data, sizeof(data)) : 0;
  if(n < 0) { out(ctx, "ERROR: not base64 (at most 200 bytes a piece)\r\n"); return; }
  char path[PATH_MAX_];
  snprintf(path, sizeof(path), "%s/incoming/%s", t->dir, file);
  char dir[64];
  FIL f;
  UINT done = 0;
  unsigned long size = 0;
  bool wrong = false;
  sdc_lock();
  snprintf(dir, sizeof(dir), "%s/incoming", t->dir);
  f_mkdir(dir);
  FRESULT r = f_open(&f, path, off == 0 ? (FA_CREATE_ALWAYS | FA_WRITE) : (FA_OPEN_APPEND | FA_WRITE));
  if(r == FR_OK) {
    size = (unsigned long)f_size(&f);
    if(size != off) wrong = true;
    else if(n) r = f_write(&f, data, (UINT)n, &done);
    FRESULT c = f_close(&f);
    if(r == FR_OK) r = c;
  }
  sdc_unlock();
  if(wrong) say(out, ctx, "ERROR: incoming/%s is %lu bytes, not %lu\r\n", file, size, off);
  else if(r != FR_OK) say(out, ctx, "ERROR: cannot write incoming/%s (%d)\r\n", file, (int)r);
  else say(out, ctx, "OK %lu\r\n", off + (unsigned long)done);
}

void lib_command(const char *args, lib_out_fn out, void *ctx) {
  char verb[12] = "";
  int skip = 0;
  const list_t *t = &amiga_list;
  if(sscanf(args, " %11s %n", verb, &skip) < 1) verb[0] = '\0';
  if(!strcmp(verb, "acorn")) {
    t = &acorn_list;
    args += skip;
    skip = 0;
    if(sscanf(args, " %11s %n", verb, &skip) < 1) verb[0] = '\0';
  }
  const char *rest = args + skip;
  if(!strcmp(verb, "version")) cmd_version(t, out, ctx);
  else if(!strcmp(verb, "changes")) { lib_lock(); cmd_changes(t, rest, out, ctx); lib_unlock(); }
  else if(!strcmp(verb, "newentry")) { lib_lock(); cmd_newentry(t, rest, out, ctx); lib_unlock(); }
  else if(!strcmp(verb, "get")) cmd_get(t, rest, out, ctx);
  else if(!strcmp(verb, "put")) cmd_put(t, rest, out, ctx);
  else if(!strcmp(verb, "remove")) cmd_remove(t, rest, out, ctx);
  else if(!strcmp(verb, "system")) cmd_system(t, rest, out, ctx);
  else if(!strcmp(verb, "read")) cmd_read(t, rest, out, ctx);
  else if(!strcmp(verb, "write")) cmd_write(t, rest, out, ctx);
  else out(ctx, "usage: lib version | changes <version> | newentry <section> | get <section>/<number> <letter> |\r\n"
                "  put <section>/<number> <letter>|- <rev> <file> | remove <section>/<number> <letter> <rev> |\r\n"
                "  system <file> <rev> | read <file> <offset> <count> | write <file> <offset> <base64>\r\n");
}

/* ---- power-on ---- */

/* a .new left by a power cut: renamed if the file it replaces is gone, else deleted */
static void recover(const char *path) {
  char tmp[PATH_MAX_];
  snprintf(tmp, sizeof(tmp), "%s.new", path);
  FILINFO fi;
  sdc_lock();
  if(f_stat(tmp, &fi) == FR_OK) {
    bool half = f_stat(path, &fi) == FR_OK;
    if(half) f_unlink(tmp);
    else f_rename(tmp, path);
    printf("lib: %s %s\r\n", half ? "dropped a half-written change to" : "finished replacing", path);
  }
  sdc_unlock();
}

typedef struct { versions_t *vs; unsigned long top; } replay_t;
static int replay_line(void *ctx, char *line, size_t len) {
  (void)len;
  replay_t *c = ctx;
  unsigned long v, e;
  char op[8], key[16];
  if(sscanf(line, "%lu %7s %15s %lu", &v, op, key, &e) == 4 && v > c->vs->version) {
    keys_set(c->vs, key, v);
    if(v > c->top) c->top = v;
  }
  return 0;
}

static void list_boot(const list_t *t) {
  FILINFO fi;
  sdc_lock();
  FRESULT r = f_stat(t->dir, &fi);
  sdc_unlock();
  if(r != FR_OK) return;                         /* no list on this card */
  recover(t->version);
  recover(t->next);
  recover(t->system);
  char path[PATH_MAX_];
  for(int s = 0; s < NSECTIONS; s++) {
    char dir[64];
    snprintf(dir, sizeof(dir), "%s/%s", t->dir, t->sections[s]);
    DIR d;
    sdc_lock();
    r = f_opendir(&d, dir);
    sdc_unlock();
    if(r != FR_OK) continue;
    char names[40][8];
    int n = 0;
    for(;;) {
      sdc_lock();
      r = f_readdir(&d, &fi);
      sdc_unlock();
      if(r != FR_OK || !fi.fname[0]) break;
      size_t len = strlen(fi.fname);
      if(len == 9 && !strcmp(fi.fname + 1, ".txt.new") && n < 40) { names[n][0] = fi.fname[0]; names[n++][1] = 0; }
    }
    sdc_lock();
    f_closedir(&d);
    sdc_unlock();
    for(int i = 0; i < n; i++) {
      snprintf(path, sizeof(path), "%s/%c.txt", dir, names[i][0]);
      recover(path);
    }
  }
  /* version.txt behind the log (a power cut after a commit): bring it up */
  versions_t *vs = pvPortMalloc(sizeof(versions_t));
  char *buf = pvPortMalloc(LINE_MAX_ + 1);
  if(vs && buf && versions_read(t, vs) == FR_OK) {
    replay_t c = { vs, vs->version };
    each_line(t->log, buf, replay_line, &c);
    if(c.top > vs->version) {
      printf("lib: version %lu -> %lu from the log\r\n", vs->version, c.top);
      vs->version = c.top;
      versions_write(t, vs);
    }
  }
  if(vs) vPortFree(vs);
  if(buf) vPortFree(buf);
}

void lib_boot(void) { list_boot(&amiga_list); }
void lib_boot_acorn(void) { list_boot(&acorn_list); }

/* ---- pad mapping: which title a floppy belongs to ---- */

typedef struct { const char *rel; size_t rel_len; unsigned long entry; bool found; } disk_t;

/* does the JSON string starting at s (after its opening quote) equal want (ignoring case)? \" \\ \/ are decoded */
static bool json_string_is(const char *s, const char *want, size_t wl) {
  size_t i = 0;
  while(*s && *s != '"') {
    char ch = *s++;
    if(ch == '\\') {
      ch = *s++;
      if(ch == 'u' || !ch) return false;          /* \uXXXX: not in our disk names */
      if(ch != '"' && ch != '\\' && ch != '/') return false;
    }
    if(i >= wl || tolower((unsigned char)ch) != tolower((unsigned char)want[i])) return false;
    i++;
  }
  return *s == '"' && i == wl;
}

static int disk_line(void *ctx, char *line, size_t len) {
  (void)len;
  disk_t *c = ctx;
  unsigned long e, rev;
  if(!line_entry(line, &e, &rev)) return 0;
  for(const char *p = strstr(line, "\"path\":\""); p; p = strstr(p + 8, "\"path\":\""))
    if(json_string_is(p + 8, c->rel, c->rel_len)) { c->entry = e; c->found = true; return 1; }
  return 0;
}

int lib_disk_title(const char *path, char *title, size_t n) {
  FILINFO fi;
  sdc_lock();
  FRESULT r = f_stat(amiga_list.version, &fi);
  sdc_unlock();
  if(r != FR_OK) return -1;
  /* "/sd/Games/P/Pinball Dreams_Disk1.adf" -> section games, letter P, "Games/P/Pinball Dreams_Disk1.adf" */
  const char *rel = path;
  if(!strncmp(rel, CARD_MOUNTPOINT "/", strlen(CARD_MOUNTPOINT) + 1)) rel += strlen(CARD_MOUNTPOINT) + 1;
  while(*rel == '/') rel++;
  const char *slash = strchr(rel, '/');
  int sec = -1;
  if(!slash) sec = section_index(&amiga_list, "workbench", 9);   /* a disk at the top of the card: a Workbench set-up's */
  else
    for(int i = 0; i < NSECTIONS; i++)
      if(strlen(section_dirs[i]) == (size_t)(slash - rel) && !strncasecmp(rel, section_dirs[i], (size_t)(slash - rel)))
        sec = i;
  if(sec < 0) return 0;
  char l = '_';
  if(strcmp(sections[sec], "workbench")) {
    const char *s2 = strchr(slash + 1, '/');
    if(!s2 || s2 != slash + 2) return 0;
    l = (char)toupper((unsigned char)slash[1]);
    if(!good_letter(l)) return 0;
  }
  char *buf = pvPortMalloc(LINE_MAX_ + 1);
  if(!buf) return 0;
  char lp[PATH_MAX_];
  letter_path(&amiga_list, lp, sizeof(lp), sec, l);
  disk_t c = { rel, strlen(rel), 0, false };
  each_line(lp, buf, disk_line, &c);
  vPortFree(buf);
  if(!c.found) return 0;
  snprintf(title, n, "%s/%lu", sections[sec], c.entry);
  return 1;
}
