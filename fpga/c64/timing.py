"""The timing violations of C64 builds (fpga/out/c64-<name>.tr):  python fpga/c64/timing.py <name> ...

Reads the tool's own totals; they are in the report twice as a check: a total without the paths to it is an error here, not a pass."""
import collections, os, re, sys
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "out")
for name in sys.argv[1:] or sys.exit(__doc__):
    s = open(os.path.join(OUT, f"c64-{name}.tr"), encoding="utf-8", errors="replace").read()
    n = {k: int(re.search(rf"<Numbers of {k} Violated Endpoints>:(\d+)", s)[1]) for k in ("Setup", "Hold")}
    print(f"{name}: {n['Setup']} setup, {n['Hold']} hold violations")
    found = collections.defaultdict(list)
    for m in re.finditer(r"^ +\d+ +(-\d+\.\d+) +(\S+) +(\S+) +(\S+):\[\w\] +(\S+):\[\w\] +(\S+)", s, re.M):
        found[m[4], m[5]].append((float(m[1]), m[2], m[3]))
    if sum(n.values()) and not found:
        sys.exit("  violations, but no path found in the report")
    for (a, b), paths in found.items():
        w = min(paths)
        print(f"  {a} -> {b}: {len(paths)} paths, worst {w[0]} ns, {w[1]} -> {w[2]}")
