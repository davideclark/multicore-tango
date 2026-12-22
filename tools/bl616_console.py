"""Type commands on the Tang's BL616 console (clock chip): python tools/bl616_console.py COM7 "pll_clk" ...
It ignores fast typing, so each character is sent on its own; ^X ^C Enter opens the console."""
import sys, time
import serial

s = serial.Serial(sys.argv[1], 115200, timeout=0.1)


def read(t):
    end, b = time.time() + t, b""
    while time.time() < end:
        d = s.read(4096)
        if d:
            b += d
            end = max(end, time.time() + 0.4)
    return b.decode("latin-1")


def send(t):
    for c in t:
        s.write(c.encode("latin-1"))
        time.sleep(0.05)


read(0.3)
send("\x18")
time.sleep(0.3)
send("\x03")
time.sleep(0.3)
send("\r")
print(repr(read(1.0)))
for c in sys.argv[2:]:
    send(c + "\r")
    print("###", c)
    print(read(1.5))
s.close()
