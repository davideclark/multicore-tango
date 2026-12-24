"""Read the text of a --probe build:  python fpga/c64/probe.py COM7 [seconds] [file]    (the format: probe.v)"""
import sys, time
import serial
N = "pll hdmi_pll pll_hid ram_ready reset1 reset0 por reset_n do_erase erasing reset_wait detach download loader_busy pause flash_ready exrom game ntsc turbo1 turbo0 easyflash clear_ram cart".split()
port, secs = sys.argv[1], float(sys.argv[2]) if len(sys.argv) > 2 else 8
p = serial.Serial(port, 115200, timeout=.2); end = time.time() + secs; raw = b""
while time.time() < end:
    raw += p.read(4096)
if len(sys.argv) > 3:
    open(sys.argv[3], "wb").write(raw)
lines = raw.decode("ascii", "replace").split("\n")[1:-1]; print(len(raw), "bytes,", len(lines), "lines"); old = None
for l in lines:
    if l[:1] == "S" and len(l) == 21:
        v = int(l[1:7], 16); on = [n for i, n in enumerate(N) if v >> (23 - i) & 1]
        s = f"clock {int(l[7:11], 16) / 10000:.2f} MHz  on: {' '.join(on)}"
        print(s if s != old else "  same", f"| processor {l[11:15]} memory {l[15:19]} frames {l[19:21]}"); old = s
    elif l[:1] == "T":
        print("trace", "after a reset" if l[1:] == "1" else "")
