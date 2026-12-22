"""The SDRAM wires in a build's timing report: python fpga/acorn/sdram_report.py <folder in fpga/build-acorn> ..."""
import glob, html, pathlib, re, sys

HERE = pathlib.Path(__file__).resolve().parents[1] / "build-acorn"
bad = False
for name in sys.argv[1:]:
    core = name.split("-")[0]
    f = glob.glob(str(HERE / name / "fpga/build-win" / core / f"{core.capitalize()}Fpga/**/tang20k_nodebugger_pitube/impl/pnr/tang20k_tr_content.html"), recursive=True)
    if len(f) != 1:
        print(name, "no report"); bad = True; continue
    t = re.sub(r"\s+", " ", html.unescape(re.sub(r"<[^>]+>", " ", open(f[0], errors="replace").read())))
    v = dict(re.findall(r"Numbers of (\w+) Violated Endpoints (\d+)", t))
    rows = re.findall(r" \d+ (-?\d+\.\d+) (\S+) (\S+) \S+:\[\w\] \S+:\[\w\] (?!0\.000 )[\d.]+ -?[\d.]+ (-?[\d.]+)", t)   # relation 0.000 = a hold path
    groups = {"read data": [r for r in rows if r[1].startswith("IO_sdram")], "write data": [r for r in rows if r[2].startswith("IO_sdram")],
              "address, commands": [r for r in rows if r[2].startswith("O_sdram")]}
    print(name, "violations", v)
    bad |= v != {"Setup": "0", "Hold": "0"}
    for g, r in groups.items():
        if not r:
            print("  ", g, "NOT IN THE REPORT"); bad = True; continue
        w = min(r, key=lambda x: float(x[0]))
        print(f"   {g}: worst slack {w[0]} ns, {w[1]} -> {w[2]}, delay {w[3]}; {len({x[1:3] for x in r})} paths")
sys.exit(bad)
