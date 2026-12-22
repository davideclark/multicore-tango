"""Start a disk of BEEB.MMB on Multicore-1 over Bluetooth, by typing (the Beeb, Master or Electron must be running).

  python tools/beeb_run.py zalaga [--list]     acorn-tango's launcher code does the typing; it is only told this board's address
"""
import pathlib
import struct
import sys
import time

root = pathlib.Path(__file__).resolve().parents[2] / "acorn-tango"
sys.path.insert(0, str(root / "web"))
import atom    # noqa: E402
import pico    # noqa: E402

pico.ADDRESS = "2C:CF:67:EC:51:B0"      # Multicore-1, never Acorn-1
want = sys.argv[1].lower()
with open(root / "downloads/sdcard/multi_disk_image.img", "rb") as f:
    card = atom.Card(f)
    f.seek(card.data + (card.root["BEEB.MMB"][0] - 2) * card.cluster)      # in one piece in the image
    cat = f.read(8192)
disks = [(i, cat[16 + i * 16:28 + i * 16].split(b"\0")[0].decode("latin-1").strip()) for i in range(511)]
found = [d for d in disks if want in d[1].lower()]
print(found[:20])
if not found or "--list" in sys.argv:
    sys.exit()
p = pico.Pico()
machine = p.running()
print(machine)
if machine not in ("beeb", "master", "electron"):
    sys.exit("no Beeb, Master or Electron is running")
p.reset(machine)
time.sleep(4)
p.type(f"*DIN 0 {found[0][0]}", machine)
time.sleep(1.5)
p.press_break(pico.SHIFT)
print("typed; started", found[0])
p.close()
