"""When the Pico stops a running Acorn to use the card (rp2040/acorn_disks.c), for each machine, on the PC. Needs gcc; a second.
python pico/tests/test_card.py"""
import glob, os, shutil, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
s = open(os.path.join(HERE, "../FPGA-Companion/src/rp2040/acorn_disks.c"), encoding="utf-8").read()
code = s[s.index("static bool shares; "):s.index("static void atom_read(void);")].replace("static void card_read_locked(void);", "")
C = r'''
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
typedef uint64_t LBA_t; typedef uint32_t TickType_t; typedef void *TaskHandle_t; typedef int SemaphoreHandle_t;
#define pdMS_TO_TICKS(x) (x)
#define pdTRUE 1
enum { ACORN_BEEB, ACORN_MASTER, ACORN_ELECTRON, ACORN_ATOM };
static int machine, present, mark, forgets, held, lists; static TickType_t now_ = 10000; static jmp_buf *none;
static TickType_t xTaskGetTickCount(void) { return now_; }
static int acorn_present(void) { return present; }
static int acorn_present_cached(void) { return present; }
static int acorn_machine(void) { return machine; }
static bool sdc_core_shares(void) { return mark; }
static void sdc_forget_tables(void) { forgets++; }
static void sys_set_val(char c, int v) { held = v; }
static void acorn_trace(const char *f, ...) {}
static int xSemaphoreTake(int s, int t) { return pdTRUE; }
static void xSemaphoreGive(int s) {}
static void card_read_locked(void) { lists++; }
static void xTaskCreate(void (*f)(void *), const char *n, int s, void *p, int q, TaskHandle_t *h) { *h = (void *)f; }
static int rounds; static jmp_buf back;
SemaphoreHandle_t sdc_lock_handle(void) { return 0; }
static void vTaskDelay(int t) { now_ += t; if(--rounds < 0) longjmp(back, 1); }
''' + code + r'''
static void keep(int ms) { rounds = ms / 250; if(!setjmp(back)) keeper_task(NULL); }
static void start(int m, int sh) { machine = m; mark = sh; present = 1; held = 0; mmb_first = 5000; mmb_count = 1000; reading = whole = card_claimed = false; card_mine = true; forgets = lists = 0; acorn_card_started(); }
#define T(x) do { if(!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); return 1; } } while(0)
#define FREE(sec, wr) T(!acorn_card_need(sec, wr) && !held && !card_mine)
#define STOPS(sec, wr) do { T(acorn_card_need(sec, wr) && held && card_mine); T(!acorn_card_need(sec, wr)); keep(3000); T(held); keep(2000); T(!held && !card_mine); } while(0)
int main(void) {
  for(int m = ACORN_BEEB; m <= ACORN_ATOM; m++) {              /* an older core: always */
    start(m, 0); STOPS(1, false); STOPS(1, true); T(!acorn_card_reader(true)); STOPS(1, false);
  }
  for(int m = ACORN_BEEB; m <= ACORN_ELECTRON; m++) {
    start(m, 1); FREE(1, false); FREE(1, true); FREE(5500, false); FREE(4999, true); FREE(6000, true); T(!lists);
    STOPS(5000, true); STOPS(5999, true); T(lists == 2);
    T(!acorn_card_reader(true) && !acorn_card_reader(false) && !forgets);
    T(acorn_card_need(5000, true)); now_ += 3000; T(!acorn_card_need(1, false)); keep(2000); T(!held);   /* other work doesn't prolong the stop */
    acorn_card_replacing("Launcher/x"); FREE(1, true);
    acorn_card_replacing("beeb.mmb"); STOPS(1, true); FREE(1, true);
    mmb_count = 0; STOPS(1, true); FREE(1, false);             /* where it lies isn't known: no writes */
  }
  start(ACORN_ATOM, 1); T(forgets == 1);
  STOPS(1, false); T(forgets == 2); STOPS(1, true);
  forgets = 0;
  T(acorn_card_reader(true)); FREE(1, false); T(acorn_card_reader(false)); T(!acorn_card_reader(false));
  STOPS(1, false);
  T(acorn_card_reader(true)); T(acorn_card_need(1, true) && held); T(acorn_card_reader(false));           /* never a write */
  T(!acorn_card_reader(true)); T(!acorn_card_need(1, false)); acorn_card_reader(false); keep(5000); T(!held);
  start(ACORN_BEEB, 1); present = 0; T(!acorn_card_need(5000, true) && !held);                            /* Amiga, C64 */
  printf("PASS\n"); return 0;
}
'''
C = C.replace("static jmp_buf *none;", "").replace("#include <stdio.h>", "#include <stdio.h>\n#include <setjmp.h>", 1)
gcc = shutil.which("gcc") or glob.glob(os.path.expanduser("~/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs*/mingw64/bin/gcc.exe"))[0]
env = dict(os.environ, PATH=os.path.dirname(gcc) + os.pathsep + os.environ["PATH"])
with tempfile.TemporaryDirectory() as d:
    c, exe = os.path.join(d, "t.c"), os.path.join(d, "t.exe"); open(c, "w").write(C)
    subprocess.run([gcc, "-O1", "-Wall", "-Wno-unused", "-o", exe, c], env=env, check=True); sys.exit(subprocess.run([exe], env=env).returncode)
