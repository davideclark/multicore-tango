"""Send commands to Multicore-1's Pico over Bluetooth, with the time each took (needs bleak). Only this board's address is used.

  python tools/pico_cmd.py version machine "ls /Games/P" """
import asyncio, sys, time
from bleak import BleakClient, BleakScanner

ADDRESS = "2C:CF:67:EC:51:B0"     # Multicore-1 (was Amiga-3)
RX, TX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e", "6e400003-b5a3-f393-e0a9-e50e24dcca9e"


async def main(commands):
    d = await BleakScanner.find_device_by_address(ADDRESS, timeout=20)
    if not d:
        sys.exit("Multicore-1 not found")
    buf = bytearray()
    async with BleakClient(d, timeout=20) as c:
        await c.start_notify(TX, lambda h, x: buf.extend(x))

        async def answer(limit):
            end = time.time() + limit
            while time.time() < end and not buf.endswith(b"\n> "):
                await asyncio.sleep(0.01)
            s = buf.decode("latin-1")
            buf.clear()
            return s
        await answer(5)
        for q in commands:
            t = time.time()
            await c.write_gatt_char(RX, (q + "\r\n").encode(), response=False)
            s = await answer(180 if q.startswith(("usb read", "usb write")) else 20)
            print(f"### {q}  ({time.time() - t:.2f} s, {len(s)} bytes)")
            print(s.replace("\r", "").removesuffix("> ").strip() if s else "(no answer)")
            if not s:
                sys.exit(1)

asyncio.run(main(sys.argv[1:]))
