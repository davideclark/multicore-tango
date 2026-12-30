"""Change away from the C64 (or another machine) again and again (Multicore-1, over Bluetooth), to each other machine in turn and at random moments:
  python tools/switch_test.py [rounds] [c64|a500|...] [others, e.g. amiga,beeb,c64]          20 by default, about half a minute each
Stops at the first change that doesn't arrive: the board then needs its power off and on. The hand-over fault: docs/c64.md."""
import os
import random
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
OTHERS = ("amiga", "beeb", "master", "electron", "atom")
WAIT_S = 90


def ask(line):
    try:
        r = subprocess.run([sys.executable, os.path.join(HERE, "pico_cmd.py"), line], capture_output=True, text=True, errors="replace", timeout=40)
        return r.stdout
    except subprocess.TimeoutExpired:
        return ""


def running():
    m = re.search(r"^running: (\w+)", ask("machine"), re.M)
    return m[1] if m else None


def change(to):
    start = time.time()
    ask(f"machine {to}")
    seen = None
    while time.time() - start < WAIT_S:
        time.sleep(2)
        seen = running()
        if seen == to:
            return round(time.time() - start)
        if seen and time.time() - start > 45:           # it answers, but the command didn't get there
            ask(f"machine {to}")
    sys.exit(f"HUNG: {to} did not start within {WAIT_S} s (last seen: {seen})")


rounds = int(sys.argv[1]) if len(sys.argv) > 1 else 20
FROM = sys.argv[2] if len(sys.argv) > 2 else "c64"
if len(sys.argv) > 3:
    OTHERS = sys.argv[3].split(",")
for i in range(rounds):
    to = OTHERS[i % len(OTHERS)]
    back = change(FROM) if running() != FROM else 0
    time.sleep(2 + 3 * random.random())
    print(f"{i + 1}: to {FROM} {back} s, {FROM} -> {to} {change(to)} s", flush=True)
print(f"{rounds} changes away from {FROM}, none hung")
