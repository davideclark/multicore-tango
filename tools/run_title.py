"""Start an Acorn title of the shared card on Multicore-1 over Bluetooth, by typing. Switches to the title's machine first.

  python tools/run_title.py zalaga [beeb|master|electron|atom] [--list]      the first title found, best match first

acorn-tango's launcher code does the work; it is only told this board's address. It writes nothing there."""
import pathlib
import sys
import time

root = pathlib.Path(__file__).resolve().parents[2] / "acorn-tango"
sys.dont_write_bytecode = True
sys.path.insert(0, str(root / "web"))
import atom       # noqa: E402
import library    # noqa: E402
import pico       # noqa: E402
import server     # noqa: E402

pico.ADDRESS = "2C:CF:67:EC:51:B0"      # Multicore-1, never Acorn-1
args = [a for a in sys.argv[1:] if not a.startswith("--")]
want, only = args[0].lower(), args[1] if len(args) > 1 else None
lib = library.Library(str(root / "downloads/sdcard/multi_disk_image.img"))
found = [t for t in lib.titles.values() if want in t["title"].lower() and t["section"] in ("beeb", "electron", "atom")
         and only in (None, t["machine"], *(("beeb",) if only == "master" else ())) and (only != "master" or t["machine"] in ("beeb", "master"))]
found.sort(key=lambda t: (not t["title"].lower().startswith(want), len(t["title"])))
for t in found[:20]:
    print(t["machine"], "|", t["title"], "|", t["publisher"], "| disk", t["disk"])
if not found or "--list" in sys.argv:
    sys.exit()
t = found[0]
machine = only or t["machine"]
disk = lib.disks.get(t["disk"])
lines, boot = (([f"*CWD {atom.FOLDER}", f"*RUN {t['program']}"], False) if disk is None
               else server.start_lines(disk, t["program"], t["how"], t["page"], machine))
p = pico.Pico()
switched = p.switch(machine, print)
if machine in server.FULL_RESET and not switched:
    p.full_reset()
    time.sleep(server.FULL_RESET_WAIT)
else:
    p.reset(machine)
time.sleep(server.BOOT_WAIT[machine])
for line in lines:
    print("typing", line)
    p.type(line, machine)
    time.sleep(server.LINE_WAIT[machine])
if boot:
    time.sleep(server.DIN_WAIT * lines[-1].count("DIN "))
    p.press_break(pico.SHIFT)
print("started", t["title"], "on", machine)
p.close()
