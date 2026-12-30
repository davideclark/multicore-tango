"""acorn_hop() from rp2040/acorn.c on the PC against a simulated chain of cores (needs gcc; a second).  python pico/tests/test_hop.py"""
import glob, os, shutil, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
s = open(os.path.join(HERE, "../FPGA-Companion/src/rp2040/acorn.c"), encoding="utf-8").read()
def cut(a, b):
    i = s.index(a); return s[i:s.index(b, i)]
HANDS = cut("#define HANDS_OVER", "\n")
names = cut("static const char *const names[", "\n")
hop = cut("int acorn_rescue_flag(void)", "static unsigned start_ms;")
leave = cut("static void leave(int r", "/* After a power-on")
C = r'''
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define AMIGA 4
#define C64 5
#define MACHINES 7
#define RESCUE 7
#define A500 6
#define AMIGA_LEAVE 0xa5
#define HOP_TIMEOUT_MS 3000
#define pdMS_TO_TICKS(x) (x)
#define debugf(...)
typedef struct { uint8_t machine, rescue; } record_t;
static record_t saved; static record_t load(void) { return saved; } static bool save(record_t r) { saved = r; return true; }
static int load_machine(void) { return saved.machine < MACHINES ? saved.machine : -1; }
static int chain[10], len, at, moving, asked, stays, steps;      // ids; -1 = a damaged core: nothing answers
static void vTaskDelay(int n) { if(moving && (moving -= n) <= 0) { moving = 0; at = (at + 1) % len; stays = 0; steps++; } }
static int running_any(void) { return moving ? -1 : chain[at]; }
static void go(void) { if(!stays || 1) moving = 250; }
static void sys_set_val(char id, int v) {
  int r = chain[at];
  if(id == 'G' && (uint8_t)v == 0xa5 && r >= 4 && r < 8) go();
  if(id == 'M') asked = v;
  if(id == 'R' && r >= 0 && r < 4 && asked != r) go();
}
static bool rescue_enter(void) { stays = chain[at] == RESCUE; return stays; }
static void acorn_trace(const char *f, ...) { }
static int hops;
''' + HANDS + "\n" + names + "\n" + leave + hop + r'''
static int bad;
static void t(const char *what, const int *c, int n, int start, int machine, int rescue, int end, int end_stays, int end_flag) {
  memcpy(chain, c, n * sizeof(int)); len = n; at = start; moving = stays = steps = 0; saved.machine = machine; saved.rescue = rescue | 7 * 4;      // update 7 installed: must stay noted
  acorn_hop();
  int r = running_any(); bool ok = r == end && stays == end_stays && saved.rescue == (end_flag | 7 * 4) && acorn_update_installed() == 7 && saved.machine == machine;
  if(!ok) bad++;
  printf("%s %-52s ends at %2d after %d steps%s\n", ok ? "ok    " : "FAILED", what, r, steps, stays ? ", stays" : "");
}
int main(void) {
  static const int full[] = { RESCUE, 4, 0, 1, 2, 3, 5 }, five[] = { RESCUE, 4, 0, 1, 2, 3 }, old[] = { 4, 0, 1, 2, 3 }, noatom[] = { RESCUE, 4, 0, 1, 2 }, broken[] = { RESCUE, 4, 0, -1, 2, 3 }, mig[] = { -1 }, test[] = { 8 };
  for(int m = 0; m < 6; m++) for(int st = 0; st < 7; st++) t("saved machine, from every core", full, 7, st, m, 0, m, 0, 0);
  for(int st = 0; st < 7; st++) t("rescue wanted, from every core", full, 7, st, 3, 1, RESCUE, 1, 0);
  t("power-on, no machine saved", full, 7, 0, 255, 0, 4, 0, 0);
  t("rescue wanted, no machine saved", full, 7, 2, 255, 1, RESCUE, 1, 0);
  t("rescue wanted, none in the chain", old, 5, 0, 2, 1, 2, 0, 0);
  t("rescue wanted, none, already at the machine", old, 5, 3, 2, 1, 2, 0, 0);
  t("rescue wanted, none, no machine saved", old, 5, 0, 255, 1, 4, 0, 0);
  t("the old chain, atom", old, 5, 0, 3, 0, 3, 0, 0);
  for(int st = 0; st < 5; st++) t("the saved machine is missing", noatom, 5, st, 3, 0, st ? noatom[st] : 4, 0, 0);
  t("a damaged Master, Beeb wanted", broken, 6, 0, 0, 0, 0, 0, 0);
  t("a damaged Master, Atom wanted: stuck there", broken, 6, 0, 3, 0, -1, 0, 0);
  t("original NanoMig, rescue wanted", mig, 1, 0, 3, 1, -1, 0, 1);
  t("an update is being written: stay, keep the note", full, 7, 0, 2, 3, RESCUE, 1, 3);
  t("an update is wanted, asked on the Beeb", full, 7, 2, 0, 2, RESCUE, 1, 2);
  t("an update is wanted, no rescue core", old, 5, 0, 2, 2, 2, 0, 0);
  for(int m = 0; m < 5; m++) for(int st = 0; st < 6; st++) t("the chain without the C64", five, 6, st, m, 0, m, 0, 0);
  for(int st = 0; st < 6; st++) t("C64 saved, not in the flash: stays on a machine", five, 6, st, 5, 0, st ? five[st] : 4, 0, 0);
  static const int noel[] = { RESCUE, 4, 0, 1, 6, 3, 5 };            // the Amiga 500 in the Electron's place
  for(int st = 0; st < 7; st++) for(int k = 1; k < 7; k++) t("the Amiga 500 in the chain", noel, 7, st, noel[k], 0, noel[k], 0, 0);
  for(int st = 0; st < 7; st++) t("rescue wanted, with the Amiga 500", noel, 7, st, 6, 1, RESCUE, 1, 0);
  for(int st = 0; st < 7; st++) t("Electron saved, not in the flash", noel, 7, st, 2, 0, st ? noel[st] : 4, 0, 0);
  t("a test build", test, 1, 0, 3, 0, 8, 0, 0);
  printf(bad ? "%d FAILED\n" : "PASS\n", bad); return bad != 0;
}
'''
gcc = shutil.which("gcc") or glob.glob(os.path.expanduser("~/AppData/Local/Microsoft/WinGet/Packages/BrechtSanders.WinLibs*/mingw64/bin/gcc.exe"))[0]
env = dict(os.environ, PATH=os.path.dirname(gcc) + os.pathsep + os.environ["PATH"])
with tempfile.TemporaryDirectory() as d:
    open(os.path.join(d, "t.c"), "w").write(C)
    exe = os.path.join(d, "t.exe")
    subprocess.run([gcc, "-Wall", "-Wno-unused", "-o", exe, os.path.join(d, "t.c")], check=True, env=env)
    sys.exit(subprocess.run([exe], env=env, timeout=30).returncode)
