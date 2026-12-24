/* FatFS on stdio, in the current directory ("card" stands for /sd) */
#pragma once
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#include <dirent.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir1(p) _mkdir(p)
#else
#define mkdir1(p) mkdir(p, 0777)
#endif
#define CARD_MOUNTPOINT "card"
typedef enum { FR_OK = 0, FR_DISK_ERR = 1, FR_INT_ERR = 2, FR_NO_FILE = 4, FR_NO_PATH = 5, FR_EXIST = 8,
               FR_INVALID_NAME = 6, FR_NOT_ENOUGH_CORE = 17 } FRESULT;
typedef unsigned UINT;
typedef struct { FILE *f; } FIL;
typedef struct { DIR *d; char path[256]; } DIR_;
#define DIR DIR_
typedef struct { char fname[300]; unsigned char fattrib; } FILINFO;
#define AM_DIR 0x10
#define FA_READ 1
#define FA_WRITE 2
#define FA_CREATE_ALWAYS 8
#define FA_OPEN_APPEND 0x30
extern int stub_fail_write;
static inline void sdc_lock(void) {}
static inline void sdc_lock_read(void) {}
static inline void sdc_unlock(void) {}
static inline FRESULT f_open(FIL *fp, const char *p, int mode) {
  const char *m = (mode & FA_OPEN_APPEND) == FA_OPEN_APPEND ? "ab" : (mode & FA_WRITE) ? "wb" : "rb";
  fp->f = fopen(p, m);
  if(fp->f) return FR_OK;
  return errno == ENOENT ? ((mode & FA_WRITE) ? FR_NO_PATH : FR_NO_FILE) : FR_DISK_ERR;
}
static inline FRESULT f_read(FIL *fp, void *b, UINT n, UINT *got) { *got = (UINT)fread(b, 1, n, fp->f); return FR_OK; }
static inline FRESULT f_write(FIL *fp, const void *b, UINT n, UINT *done) {
  if(stub_fail_write) { *done = 0; return FR_DISK_ERR; }
  *done = (UINT)fwrite(b, 1, n, fp->f); return FR_OK;
}
static inline FRESULT f_close(FIL *fp) { fclose(fp->f); return FR_OK; }
static inline FRESULT f_unlink(const char *p) {
  struct stat st;
  if(stat(p, &st) != 0) return FR_NO_FILE;
  if(S_ISDIR(st.st_mode)) return rmdir(p) == 0 ? FR_OK : FR_DISK_ERR;
  return remove(p) == 0 ? FR_OK : FR_DISK_ERR;
}
static inline FRESULT f_rename(const char *a, const char *b) { return rename(a, b) == 0 ? FR_OK : FR_DISK_ERR; }
static inline FRESULT f_mkdir(const char *p) { return mkdir1(p) == 0 ? FR_OK : (errno == EEXIST ? FR_EXIST : FR_NO_PATH); }
static inline FRESULT f_stat(const char *p, FILINFO *fi) {
  struct stat st;
  if(stat(p, &st) != 0) return FR_NO_FILE;
  fi->fattrib = S_ISDIR(st.st_mode) ? AM_DIR : 0;
  return FR_OK;
}
static inline FRESULT f_opendir(DIR *d, const char *p) {
  d->d = opendir(p);
  snprintf(d->path, sizeof(d->path), "%s", p);
  return d->d ? FR_OK : FR_NO_PATH;
}
static inline FRESULT f_readdir(DIR *d, FILINFO *fi) {
  struct dirent *e;
  do e = readdir(d->d); while(e && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")));
  if(!e) { fi->fname[0] = 0; return FR_OK; }
  snprintf(fi->fname, sizeof(fi->fname), "%s", e->d_name);
  char full[600];
  snprintf(full, sizeof(full), "%s/%s", d->path, e->d_name);
  struct stat st;
  fi->fattrib = (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) ? AM_DIR : 0;
  return FR_OK;
}
static inline FRESULT f_closedir(DIR *d) { closedir(d->d); return FR_OK; }
static inline unsigned long f_size(FIL *fp) {
  long at = ftell(fp->f);
  fseek(fp->f, 0, SEEK_END);
  long n = ftell(fp->f);
  fseek(fp->f, at, SEEK_SET);
  return (unsigned long)n;
}
static inline FRESULT f_lseek(FIL *fp, unsigned long o) { return fseek(fp->f, (long)o, SEEK_SET) == 0 ? FR_OK : FR_DISK_ERR; }
