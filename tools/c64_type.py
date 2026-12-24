"""Type on Multicore-1's C64 over Bluetooth (needs bleak). Each argument is a line, ended with Enter; =<seconds> waits.

  python tools/c64_type.py @run          the first program of the disk in the drive: loads it and starts it
  python tools/c64_type.py 'LOAD"*",8,1' =60 RUN

@run puts R, shift-U (short for RUN) and Enter into the C64's own keyboard buffer before the load; BASIC takes them from there when
the load is done. Typing RUN after a guessed time loses letters: the C64 hardly looks at its keyboard while it loads (user saw "UN").

Refuses if another machine runs. Keys are held 60 ms: the C64 looks at its keyboard 50 or 60 times a second."""
import asyncio, sys, time
from bleak import BleakClient, BleakScanner

ADDRESS = "2C:CF:67:EC:51:B0"     # Multicore-1 only, as in pico_cmd.py
RX, TX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e", "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

SHIFT = 0xE1
KEYS = {c: (0x04 + i, 0) for i, c in enumerate("ABCDEFGHIJKLMNOPQRSTUVWXYZ")}
KEYS |= {c: (0x1E + i, 0) for i, c in enumerate("1234567890")}
# the C64's own keys, by the core's table (fpga64_keyboard.vhd): not where a PC keyboard shows them
KEYS |= {" ": (0x2C, 0), "\n": (0x28, 0), ",": (0x36, 0), ".": (0x37, 0), "/": (0x38, 0), ":": (0x33, 0), ";": (0x34, 0),
         "-": (0x2D, 0), "+": (0x2E, 0), "*": (0x30, 0), "@": (0x2F, 0), "=": (0x43, 0),
         "!": (0x1E, 1), '"': (0x1F, 1), "#": (0x20, 1), "$": (0x21, 1), "%": (0x22, 1), "(": (0x26, 1), ")": (0x27, 1),
         "<": (0x36, 1), ">": (0x37, 1), "?": (0x38, 1)}


async def main(items):
    bad = {c for s in items if not s.startswith("=") for c in s.upper() if c not in KEYS}
    if bad:
        sys.exit(f"no key for {bad}")
    d = await BleakScanner.find_device_by_address(ADDRESS, timeout=20)
    if not d:
        sys.exit("Multicore-1 not found")
    buf = bytearray()
    async with BleakClient(d, timeout=20) as c:
        await c.start_notify(TX, lambda h, x: buf.extend(x))

        async def answer(limit=10):
            end = time.time() + limit
            while time.time() < end and not buf.endswith(b"\n> "):
                await asyncio.sleep(0.005)
            s = buf.decode("latin-1")
            buf.clear()
            return s

        async def ask(q):
            await c.write_gatt_char(RX, (q + "\r\n").encode(), response=False)
            return await answer()

        async def key(usage, act):
            s = await ask(f"key {usage:02x} {act}")
            if "OK" not in s:
                sys.exit(f"key {usage:02x} {act}: {s!r}")
        await answer(5)
        s = await ask("machine")
        if "running: c64" not in s:
            sys.exit("the C64 isn't running: " + s.split("\r")[0])
        try:
            for item in items:
                if item.startswith("="):
                    await asyncio.sleep(float(item[1:]))
                    continue
                for ch in item.upper() + "\n":
                    usage, shift = KEYS[ch]
                    if shift:
                        await key(SHIFT, "down")
                        await asyncio.sleep(0.03)
                    await key(usage, "down")
                    await asyncio.sleep(0.06)
                    await key(usage, "up")
                    if shift:
                        await key(SHIFT, "up")
                    await asyncio.sleep(0.04)
                await asyncio.sleep(0.4)
                print("typed", item, flush=True)
        finally:
            await ask("key release")

RUN = 'POKE631,82:POKE632,213:POKE633,13:POKE198,3:LOAD"*",8,1'
asyncio.run(main([RUN if s == "@run" else s for s in sys.argv[1:]]))
