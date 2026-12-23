"""The settings store of rp2040/acorn.c on the PC: 500 starts with random saves; nothing is lost, and with up to eight saves per start no save
has to erase (it would put the USB devices to sleep). Needs gcc; a second.  python pico/tests/test_store.py"""
import glob, os, shutil, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
s = open(os.path.join(HERE, "../FPGA-Companion/src/rp2040/acorn.c"), encoding="utf-8").read()
code = s[s.index("#define STORE_OFFSET"):s.index("int acorn_core(void)")].replace("extern char __flash_binary_end;", "")
C = r'''
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#define FLASH_SECTOR_SIZE 4096
#define FLASH_PAGE_SIZE 256
#define PICO_FLASH_BANK_STORAGE_OFFSET 0x2000
#define PICO_OK 0
static uint8_t flash[0x4000]; static int erases;
#define XIP_BASE ((uintptr_t)flash)
#define XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE XIP_BASE
#define __flash_binary_end flash[100]
static void inside(uint32_t a, size_t n) { if(a < 0x1000 || a + n > 0x2000) { printf("FAILED: outside the store\n"); exit(1); } }
static void flash_range_erase(uint32_t a, size_t n) { inside(a, n); erases++; memset(flash + a, 0xff, n); }
static void flash_range_program(uint32_t a, const uint8_t *p, size_t n) { inside(a, n); for(size_t i = 0; i < n; i++) flash[a + i] &= p[i]; }
static int flash_safe_execute(void (*f)(void *), void *p, uint32_t t) { f(p); return PICO_OK; }
''' + code + r'''
int main(void) {
  memset(flash, 0xff, sizeof(flash)); srand(3);
  record_t want = load(); int tidied = 0;
  for(int start = 0; start < 500; start++) {
    erases = 0; erased = false; acorn_store_tidy(); tidied += erases; erases = 0;
    record_t r = load(); if(memcmp(&r, &want, sizeof(r))) { printf("FAILED: lost at start %d\n", start); return 1; }
    for(int k = rand() % 9; k > 0; k--) { r.machine = rand() % 5; r.rescue = rand(); if(!save(r)) { printf("FAILED: not saved\n"); return 1; } want = load(); if(want.machine != r.machine || want.rescue != r.rescue) return 1; }
    if(erases || acorn_store_erased()) { printf("FAILED: a save erased, start %d\n", start); return 1; }
  }
  if(!tidied) return 1;
  for(int k = 0; k < 40; k++) { record_t r = load(); r.rescue = k; if(!save(r) || acorn_store_erased() != (erases > 0) || load().rescue != k) { printf("FAILED\n"); return 1; } erases = 0; }
  printf("%d starts tidied\nPASS\n", tidied); return 0;
}
'''
gcc = shutil.which("gcc") or glob.glob(os.path.expanduser("~/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs*/mingw64/bin/gcc.exe"))[0]
env = dict(os.environ, PATH=os.path.dirname(gcc) + os.pathsep + os.environ["PATH"])
with tempfile.TemporaryDirectory() as d:
    c, exe = os.path.join(d, "t.c"), os.path.join(d, "t.exe"); open(c, "w").write(C)
    subprocess.run([gcc, "-O1", "-Wall", "-Wno-unused", "-o", exe, c], env=env, check=True); sys.exit(subprocess.run([exe], env=env).returncode)
