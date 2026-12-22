"""Start a title of the Atom Software Archive on Multicore-1 over Bluetooth, by typing (the Atom must be running).

  python tools/atom_run.py galaxian          acorn-tango's launcher code does the work; it is only told this board's address
"""
import pathlib
import sys
import time

root = pathlib.Path(__file__).resolve().parents[2] / "acorn-tango"
sys.path.insert(0, str(root / "web"))
import atom    # noqa: E402
import pico    # noqa: E402

pico.ADDRESS = "2C:CF:67:EC:51:B0"      # Multicore-1, never Acorn-1
want = sys.argv[1].lower()
found = [t for t in atom.index(str(root / "downloads/sdcard/multi_disk_image.img")) if want in t["title"].lower()]
for t in found[:20]:
    print(t["number"], t["title"], "|", t["publisher"])
if not found or "--list" in sys.argv:
    sys.exit()
p = pico.Pico()
print(p.command("machine"))
if p.running() != "atom":
    sys.exit("the Atom isn't running")
p.reset("atom")
time.sleep(3)
p.type(f"*CWD {atom.FOLDER}", "atom")
time.sleep(0.5)
p.type(f"*RUN {found[0]['number']}", "atom")
print("typed; started", found[0]["title"])
p.close()
