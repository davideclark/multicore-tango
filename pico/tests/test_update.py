"""The Pico's update code (rp2040/update.c, usbstick.c) on the PC, with a flash and a stick in memory: good and bad files, and the power cut, the
stick pulled out and a flash fault at every single step (needs gcc; about half a minute).  python pico/tests/test_update.py"""
import glob, os, random, shutil, subprocess, sys, tempfile, zlib
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); SRC = os.path.join(HERE, "../FPGA-Companion/src/rp2040")
sys.path.insert(0, os.path.join(HERE, "../../tools")); import make_update as M
H = r'''
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
typedef unsigned TickType_t; typedef unsigned UINT; typedef unsigned long DWORD; typedef unsigned char BYTE;
#define pdMS_TO_TICKS(x) (x)
#define portTICK_PERIOD_MS 1
#define portMAX_DELAY 0xffffffffu
void vTaskDelay(unsigned); TickType_t xTaskGetTickCount(void);
#define pvPortMalloc malloc
#define vPortFree free
typedef int FRESULT; enum { FR_OK, FR_DISK_ERR, FR_NOT_READY = 3, FR_NO_FILE, FR_NOT_ENABLED = 12, FR_NO_FILESYSTEM, FR_NOT_ENOUGH_CORE = 17 };
#define FA_READ 1
#define AM_DIR 16
#define AM_HID 2
#define AM_SYS 4
typedef struct { int x; } FATFS; typedef struct { uint32_t pos; int no; } FIL; typedef struct { int n; } DIR;
typedef struct { char fname[256]; BYTE fattrib; uint32_t fsize; } FILINFO;
FRESULT f_getfree(const char *, DWORD *, FATFS **); FRESULT f_mount(FATFS *, const char *, int); FRESULT f_open(FIL *, const char *, int); FRESULT f_close(FIL *);
FRESULT f_read(FIL *, void *, UINT, UINT *); FRESULT f_lseek(FIL *, uint32_t); uint32_t f_size(FIL *); FRESULT f_opendir(DIR *, const char *); FRESULT f_readdir(DIR *, FILINFO *); FRESULT f_closedir(DIR *);
bool mcu_hw_usb_msc_present(void); uint32_t mcu_hw_usb_msc_info(uint16_t *, uint16_t *); uint32_t mcu_hw_usb_msc_recovered(void); void mcu_hw_usb_msc_fault(int, int);
int acorn_rescue_flag(void); bool acorn_rescue_set(int); bool acorn_update_done(int); int acorn_update_installed(void); void acorn_trace(const char *, ...); void acorn_machine_switch(void);
'''
C = r'''
#include <stdio.h>
#include <setjmp.h>
#include "ff.h"
#include "update.c"
#undef BUF
#include "usbstick.c"
static uint8_t flash[0x800000], before[0x800000], *data; static uint32_t size; static int files = 1, noted, stick_in = 1, away, switched;
static long step, cut_at = -1, pull_at = -1, bad_at = -1, flash_at = -1, erases, touched; static jmp_buf off, idle; static unsigned now;
static void tick(void) { step++; if(step == cut_at) longjmp(off, 1); if(step == pull_at) { stick_in = 0; away = 0; } }
void vTaskDelay(unsigned n) { now += n; if(!stick_in && ++away > 60) stick_in = 1; else if(stick_in && !noted) longjmp(idle, 1); static unsigned long stuck; if(++stuck > 100000000ul) exit(9); if(now > 4000000) longjmp(idle, 2); }
TickType_t xTaskGetTickCount(void) { return now; }
bool mcu_hw_usb_msc_present(void) { return stick_in; } uint32_t mcu_hw_usb_msc_info(uint16_t *a, uint16_t *b) { return stick_in; } uint32_t mcu_hw_usb_msc_recovered(void) { return 0; } void mcu_hw_usb_msc_fault(int n, int after) { }
FRESULT f_getfree(const char *p, DWORD *n, FATFS **f) { return FR_OK; } FRESULT f_mount(FATFS *f, const char *p, int o) { return stick_in ? FR_OK : FR_NOT_READY; }
FRESULT f_open(FIL *f, const char *p, int m) { f->pos = 0; return stick_in ? FR_OK : FR_DISK_ERR; } FRESULT f_close(FIL *f) { return 0; }
FRESULT f_read(FIL *f, void *b, UINT want, UINT *n) { tick(); *n = 0; if(!stick_in || step == bad_at) return FR_DISK_ERR; *n = f->pos + want > size ? (f->pos > size ? 0 : size - f->pos) : want; memcpy(b, data + f->pos, *n); f->pos += *n; return 0; }
FRESULT f_lseek(FIL *f, uint32_t p) { f->pos = p; return 0; } uint32_t f_size(FIL *f) { return size; }
FRESULT f_opendir(DIR *d, const char *p) { d->n = 0; return stick_in ? 0 : 1; } FRESULT f_closedir(DIR *d) { return 0; }
FRESULT f_readdir(DIR *d, FILINFO *i) { memset(i, 0, sizeof(*i)); if(d->n == 0) strcpy(i->fname, "readme.txt"); else if(d->n <= files) sprintf(i->fname, "u%d.TUP", d->n); d->n++; return 0; }
int acorn_rescue_flag(void) { return noted; } bool acorn_rescue_set(int v) { tick(); noted = v; return true; } bool acorn_update_done(int r) { if(r != 7) { printf("wrong release noted\n"); exit(5); } return acorn_rescue_set(0); } int acorn_update_installed(void) { return 6; } void acorn_trace(const char *f, ...) { } void acorn_machine_switch(void) { switched = 1; longjmp(idle, 1); }
bool rescue_here(void) { return true; } void rescue_text(int r, int c, const char *s) { if(getenv("SHOW") && s[0] != 32 && !strstr(s, "Writing")) printf("%2d |%s|\n", r, s); if(c + strlen(s) > 45 || r > 29) { printf("text too wide\n"); exit(8); } }
void rescue_advice(const char *a, const char *b, const char *c) { if(strlen(a) > 43 || strlen(b) > 43 || strlen(c) > 43) { printf("advice too wide\n"); exit(8); } }
uint32_t rescue_crc32(uint32_t crc, const uint8_t *p, size_t n) { static uint32_t t[256]; if(!t[1]) for(int i = 0; i < 256; i++) { uint32_t c = i; for(int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1; t[i] = c; } crc = ~crc; while(n--) crc = crc >> 8 ^ t[(crc ^ *p++) & 255]; return ~crc; }
int rescue_erase(uint32_t a) { if(a < 0x90000 || a & 0xffff || a >= 0x800000) { printf("bad erase %x\n", a); exit(7); } erases++; if(!noted || noted != 3) { printf("erased without the note\n"); exit(6); }
  memset(flash + a, 0x5a, 0x8000); tick(); if(step == flash_at) return 5; memset(flash + a, 0xff, 0x10000); return 0; }
int rescue_write(uint32_t a, const uint8_t p[256]) { if(a < 0x90000 || a & 255) exit(7); tick(); for(int i = 0; i < 256; i++) flash[a + i] &= step == flash_at ? p[i] ^ 1 : p[i]; return 0; }
int rescue_crc(uint32_t a, uint32_t n, uint32_t *c) { tick(); if(a + n > 0x800000) exit(7); *c = rescue_crc32(0, flash + a, n); return 0; }
static int load(const char *p, uint8_t *to, uint32_t max) { FILE *f = fopen(p, "rb"); int n = fread(to, 1, max, f); fclose(f); return n; }
int main(int argc, char **argv) {          // file image-before image-after what from to stride files
  static uint8_t after[0x800000]; data = malloc(0x900000); size = load(argv[1], data, 0x900000); load(argv[2], before, 0x800000); load(argv[3], after, 0x800000);
  const char *what = argv[4]; long from = atol(argv[5]), to = atol(argv[6]), by = atol(argv[7]), runs = 0, done = 0, none = 0; files = atoi(argv[8]); long most = 0;
  for(long at = from; at < to; at += by, runs++) {
    memcpy(flash, before, 0x800000); step = erases = 0; now = 0; noted = 0; stick_in = 1; switched = 0; busy = false; cut_at = pull_at = bad_at = flash_at = -1;
    char out[700]; update_cmd("start 7", out, sizeof(out)); if(!noted) noted = 2; step = 0;
    if(*what == 'c') cut_at = at; if(*what == 'p') pull_at = at; if(*what == 'b') bad_at = at; if(*what == 'f') flash_at = at;
    volatile int starts = 0;
    for(;;) {
      if(++starts > 5) { printf("%s at %ld: never finishes\n", what, at); return 1; }
      if(setjmp(off)) { cut_at = -1; busy = false; if(!noted) { switched = 1; break; } continue; }          // power back on: the note decides
      int r = setjmp(idle); if(r) { if(r == 2 && noted) { busy = false; continue; } break; }
      update_run(NULL);
    }
    if(step > most) most = step;
    bool same = !memcmp(flash, after, 0x800000), old = !memcmp(flash, before, 0x800000);
    if(noted || (!same && !old) || (!same && erases)) { printf("%s at %ld: FAILED, note %d, %s, %ld erases\n", what, at, noted, same ? "written" : "NEITHER OLD NOR NEW", erases); return 1; }
    if(same) done++; else none++;
  }
  printf("%ld runs: %ld installed, %ld unchanged; %ld steps at most\n", runs, done, none, most); return 0;
}
'''
rnd = random.Random(5)
gcc = shutil.which("gcc") or glob.glob(os.path.expanduser("~/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs*/mingw64/bin/gcc.exe"))[0]
env = dict(os.environ, PATH=os.path.dirname(gcc) + os.pathsep + os.environ["PATH"]); bad = 0
with tempfile.TemporaryDirectory() as d:
    r = os.path.join(d, "rp2040"); os.mkdir(r)
    for f in ("update.c", "usbstick.c", "rescue.h"): shutil.copy(os.path.join(SRC, f), r)
    for f in ("FreeRTOS.h", "task.h", "ff.h", "acorn.h", "../mcu_hw.h"): open(os.path.join(r, f), "w").write("#pragma once\n#include \"all.h\"\n")
    open(os.path.join(d, "all.h"), "w").write("#pragma once\n" + H); open(os.path.join(r, "t.c"), "w").write(C); exe = os.path.join(d, "t.exe")
    x = subprocess.run([gcc, "-O2", "-Wall", "-Wno-unused", "-Wno-format-truncation", "-Wno-misleading-indentation", "-Wno-clobbered", "-I", d, "-I", r, "-o", exe, os.path.join(r, "t.c")], env=env, capture_output=True, text=True)
    if x.returncode: sys.exit(x.stderr)
    if x.stderr: print(x.stderr[:1500])
    old = bytearray(rnd.randbytes(0x800000)); new = bytearray(old)
    parts = {"kick13": rnd.randbytes(0x40000), "beeb": rnd.randbytes(100001), "c64-roms": rnd.randbytes(0x20000)}
    old[0x660000:0x680000] = new[0x660000:0x680000] = parts["c64-roms"]                       # already right: must be skipped
    for n in ("kick13", "beeb"):
        a = M.AREAS[n][0]; k = len(parts[n]); e = a + (k + 0xffff & ~0xffff); new[a:e] = b"\xff" * (e - a); new[a:a + k] = parts[n]
    good = M.make(7, "Test 2: all five machines, the BBC Micro core as before", parts)
    def put(n, b): p = os.path.join(d, n); open(p, "wb").write(b); return p
    pold, pnew = put("old", old), put("new", new)
    def run(a): x = subprocess.run([exe, *map(str, a)], env=env, capture_output=True, text=True, timeout=170); return x.returncode, x.stdout.strip() or f"exit {x.returncode}"
    def head(f):                                    # a header changed on purpose, with a right checksum
        t = good[:4096].decode().split("end ")[0]; u = f(t); assert u != t; u += f"end {zlib.crc32(u.encode()):08x}\n"; return u.encode().ljust(4096) + good[4096:]
    flip = lambda at: good[:at] + bytes([good[at] ^ 4]) + good[at + 1:]
    g = put("good", good); n = 1900                 # more steps than one update has
    jobs = [("good file", (g, pold, pnew, "none", 0, 1, 1, 1), "1 installed"), ("already installed", (g, pnew, pnew, "none", 0, 1, 1, 1), "1 installed")]
    for w in ("cut", "pull", "bad read", "flash fault"):
        jobs += [(f"{w}, every step ({k + 1}/3)", (g, pold, pnew, w, 1 + k, n, 3, 1), "runs") for k in range(3)]
    H2 = lambda a, b: (lambda t: t.replace(a, b))
    for what, blob in {"one bit wrong in the header": flip(40), "one bit wrong in a part": flip(200000), "one bit wrong in the last part": flip(4096 + 0x40000 + 102400 + 9), "cut short": good[:-5000], "empty": b"", "another file": rnd.randbytes(9000),
                       "newer format": head(H2("UPDATE 1", "UPDATE 2")), "another board": head(H2("dualdb9", "x")), "another layout": head(H2("layout 1", "layout 2")), "signed": head(H2("none", "abc")),
                       "the rescue core as a part": head(H2("part beeb 170000", "part beeb 0")), "unknown part": head(H2("part beeb", "part rescue")), "too long for its place": head(H2("170000 186a1", "170000 e0001")),
                       "a line we don't know": head(H2("layout 1\n", "layout 1\nneeds x\n")), "a part twice": head(lambda t: t + t.split("\n")[-2] + "\n")}.items():
        jobs.append((what, (put("b%d" % len(jobs), blob), pold, pnew, "none", 0, 1, 1, 1), "0 installed"))
    jobs += [("two update files", (g, pold, pnew, "none", 0, 1, 1, 2), "0 installed"), ("no update file", (g, pold, pnew, "none", 0, 1, 1, 0), "0 installed")]
    with ThreadPoolExecutor(6) as ex:
        for (name, _, want), (code, text) in zip(jobs, ex.map(lambda j: run(j[1]), jobs)):
            ok = code == 0 and want in text; bad += not ok; print("ok    " if ok else "FAILED", f"{name:34}", text)
print(f"{bad} FAILED" if bad else "PASS"); sys.exit(bad != 0)
