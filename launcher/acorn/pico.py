"""The board's Pico over Bluetooth, for typing on an Acorn: acorn-tango's web/pico.py (at d537568).

Changed from the original: the board is given (board.py, with its Bluetooth address) and its name is checked at every
connection; nothing but questions goes to it while the Amiga runs; a switch keeps the WiFi side quiet meanwhile.

One command at a time through the Pico's own shell. The link is opened when needed and closed after a few idle minutes,
because the Pico takes only one at a time (tools/*.py can't connect while the launcher holds it)."""
import asyncio
import re
import threading
import time

from bleak import BleakClient, BleakScanner

HARMLESS = re.compile(r"(machine( [a-z]+)?|name|version|wifi status)$")
RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"
IDLE = 240
SWITCH_S = 75

SHIFT, CTRL, RETURN, BREAK, CAPS = 0xE1, 0xE0, 0x28, 0x45, 0x39

# Where each machine has its symbols, as in pico/FPGA-Companion/src/rp2040/acorn_keys.c: symbol -> (key, modifier)
COMMON = {**{chr(65 + i): (4 + i, 0) for i in range(26)}, **{c: (0x1E + i, 0) for i, c in enumerate("1234567890")},
          **{c: (0x1E + i, SHIFT) for i, c in enumerate("!\"#$%&'()")},
          " ": (0x2C, 0), "-": (0x2D, 0), "=": (0x2D, SHIFT), ";": (0x33, 0), "+": (0x33, SHIFT), ":": (0x34, 0), "*": (0x34, SHIFT),
          ",": (0x36, 0), "<": (0x36, SHIFT), ".": (0x37, 0), ">": (0x37, SHIFT), "/": (0x38, 0), "?": (0x38, SHIFT)}
BBC = {**COMMON, "^": (0x2E, 0), "~": (0x2E, SHIFT), "\\": (0x64, 0), "|": (0x64, SHIFT), "@": (0x35, 0), "[": (0x2F, 0),
       "{": (0x2F, SHIFT), "]": (0x30, 0), "}": (0x30, SHIFT), "_": (0x31, 0), "`": (0x31, SHIFT)}
ELECTRON = {**COMMON, "@": (0x27, SHIFT), "[": (0x4D, SHIFT), "^": (0x50, SHIFT), "|": (0x4F, SHIFT), "_": (0x51, SHIFT),
            "`": (0x52, SHIFT), "]": (0x4D, CTRL), "~": (0x50, CTRL), "\\": (0x4F, CTRL), "}": (0x51, CTRL), "{": (0x52, CTRL)}
KEYS = {"beeb": BBC, "master": BBC, "electron": ELECTRON, "atom": COMMON}
MACHINES = ("beeb", "master", "electron", "atom")
OTHERS = {"amiga": "Amiga", "a500": "Amiga 500", "c64": "Commodore 64"}


class PicoError(Exception):
    pass


class AmigaRuns(PicoError):
    """Refused: it is for an Acorn, and the Amiga runs."""


def key_commands(text, machine):
    """The Pico 'key' commands that type text (capitals: the machines start with Caps Lock on) with Return after it."""
    out = []
    for ch in text.upper():
        if ch not in KEYS[machine]:
            raise PicoError(f"no key for {ch!r} on the {machine}")
        key, mod = KEYS[machine][ch]
        out += ([f"key {mod:02x} down"] if mod else []) + [f"key {key:02x} tap"] + ([f"key {mod:02x} up"] if mod else [])
    return out + [f"key {RETURN:02x} tap"]


def batches(commands, size=180):
    """Key commands grouped to go to the Pico in one message each (its input buffer holds 256 bytes). The same key twice
    starts a new message: the round trip is the pause in which the machine sees the key come up."""
    out, last = [], None
    for c in commands:
        key = c if c.endswith("tap") else None
        if not out or key and key == last or sum(len(x) + 1 for x in out[-1]) + len(c) + 1 > size:
            out.append([])
        out[-1].append(c)
        last = key or last
    return out


class Pico:
    def __init__(self, board):
        self.board = board
        self.here = None                        # the machine that runs, asked once per connection (another one restarts the Pico)
        self.loop = asyncio.new_event_loop()
        self.client = None
        self.buf = bytearray()
        self.news = None
        self.used = 0
        self.lock = threading.RLock()           # held for a whole Play, so nothing types in between
        self.machine = None                     # what it said last
        self.version = ""
        threading.Thread(target=self.loop.run_forever, daemon=True).start()
        threading.Thread(target=self._idle, daemon=True).start()

    def _do(self, coroutine, limit):
        future = asyncio.run_coroutine_threadsafe(coroutine, self.loop)
        try:
            return future.result(limit)
        except PicoError:
            raise
        except Exception as e:
            future.cancel()
            raise PicoError(str(e) or type(e).__name__)

    # ---- in the Bluetooth thread
    async def _answer(self, seconds, count=1):
        end = time.time() + seconds
        while not self.buf.endswith(b"> ") or self.buf.count(b"> ") < count:
            if not self.client or not self.client.is_connected:
                raise PicoError("the Pico dropped the connection")
            if time.time() > end:
                raise PicoError("the Pico did not answer")
            self.news.clear()
            try:
                await asyncio.wait_for(self.news.wait(), 0.25)
            except asyncio.TimeoutError:
                pass
        s = self.buf[:-2].decode("latin-1").strip()
        self.buf.clear()
        return s

    async def _open(self, find):
        device = await BleakScanner.find_device_by_address(self.board.bluetooth, timeout=find)
        if not device:
            raise PicoError(f"{self.board.name} not found over Bluetooth (is it on, or is a phone connected to it?)")
        self.here = None
        self.news = asyncio.Event()
        self.buf.clear()

        def received(_, data):
            self.buf.extend(data)
            self.news.set()
        client = BleakClient(device, timeout=15)
        await client.connect()
        self.client = client
        try:
            await client.start_notify(TX, received)
            await self._answer(6)
        except BaseException:
            await self._close()
            raise

    async def _close(self):
        client, self.client = self.client, None
        if client:
            try:
                await client.disconnect()
            except Exception:
                pass

    async def _ask(self, command):
        await self.client.write_gatt_char(RX, (command + "\r\n").encode("ascii"), response=False)
        return await self._answer(6)

    async def _ask_all(self, commands):
        """Several commands in as few radio messages as fit; the answers, one for each."""
        data = "".join(c + "\r" for c in commands).encode("ascii")
        step = max(20, self.client.mtu_size - 3)
        for i in range(0, len(data), step):
            await self.client.write_gatt_char(RX, data[i:i + step], response=False)
        return [a.strip() for a in (await self._answer(6, len(commands)) + "\r\n").split("> ")]

    # ---- for the server's threads
    def connected(self):
        c = self.client
        return bool(c and c.is_connected)

    def connect(self, find=12):
        with self.lock:
            if self.connected():
                return
            self._do(self._close(), 10)
            self._do(self._open(find), find + 30)
            self.used = time.time()
            self.version = self._do(self._ask("version"), 10)
            if f"host: {self.board.name}" not in self._do(self._ask("name"), 10).lower().splitlines():
                self.close()
                raise PicoError(f"this Pico is not {self.board.name}: nothing sent")

    def _guard(self, commands):
        """Keys, resets and settings are for an Acorn: they must not reach a program on the Amiga."""
        if all(HARMLESS.match(c) for c in commands):
            return
        if not self.here:
            self.running()
        if self.here not in MACHINES:
            raise AmigaRuns(f"the {OTHERS.get(self.here, self.here)} is running; this needs an Acorn")

    def close(self):
        with self.lock:
            self._do(self._close(), 10)

    def command(self, command):
        with self.lock:
            self.connect()
            self._guard([command])
            self.used = time.time()
            try:
                return self._do(self._ask(command), 10)
            except PicoError:
                self.close()
                raise

    def batch(self, commands):
        with self.lock:
            self.connect()
            self._guard(commands)
            self.used = time.time()
            try:
                return self._do(self._ask_all(commands), 10)
            except PicoError:
                self.close()
                raise

    def running(self):
        """The machine that runs now."""
        for line in self.command("machine").splitlines():
            if line.startswith("running: "):
                self.machine = self.here = line[9:].split()[0]
                return self.machine
        raise PicoError("the Pico doesn't say which machine runs")

    def keys(self, commands, hold=0, fast=False, pause=0):
        with self.lock:
            self.connect()
            try:
                for group in batches(commands) if fast else [[c] for c in commands]:
                    if pause:
                        time.sleep(pause)
                    for c, r in zip(group, self.batch(group), strict=True):
                        if not r.startswith("OK"):
                            raise PicoError(f"{c}: {r}")
                time.sleep(hold)
            finally:
                if self.connected() and self.here in MACHINES:
                    self.command("key release")     # never leave Shift down

    def type(self, text, machine):
        # grouped keys garble lines on the Electron and the Atom: the Pico's queue then holds keys too briefly or too close
        # together for them (an Electron simulation lost most of 'OS."DIN 0 912":OS."EXEC !BOOT"'; one key a message: none)
        # and on the Electron a key message that arrives within about 6 ms of the last loses keys (Bluetooth sometimes
        # delivers them that close: "Bad command"); from 10 ms on none were lost, so 40 ms
        self.keys(key_commands(text, machine), fast=machine in ("beeb", "master"), pause=0.04 if machine == "electron" else 0)

    def press_break(self, modifier=0):
        """Shift stays down for a while: the disk ROM looks at it late in the restart, later on the Electron than on the Beeb."""
        tap = [f"key {BREAK:02x} tap"]
        self.keys([f"key {modifier:02x} down"] + tap if modifier else tap, hold=2 if modifier == SHIFT else 0)

    def reset(self, machine=None):
        """Ctrl+Break (the Atom: Break, because with Ctrl it leaves its card interface off), after letting go of what a real keyboard may hold down: Break doesn't clear held keys in these cores,
        and an A500's Caps Lock counts as held for as long as its light is on. The tap's release clears them; if Caps Lock
        wasn't held, the tap turns it over, and the reset sets it back."""
        self.let_go()
        self.press_break(0 if machine == "atom" else CTRL)

    def let_go(self):
        self.keys([f"key {k:02x} tap" for k in (CAPS, SHIFT, CTRL)])

    def full_reset(self):
        """The core's power-up reset: it copies its ROMs from the flash again, which no kind of Break does. Held keys are
        let go of first, as in reset(): no Ctrl+Break is needed after it."""
        self.let_go()
        r = self.command("reset")
        if not r.startswith("OK"):
            raise PicoError(f"reset: {r}")

    def switch(self, machine, log):
        """Change the machine and wait until the Pico, which restarts with it, says it runs."""
        if machine not in MACHINES:
            raise PicoError(f"no machine {machine}")
        with self.lock:
            if self.running() == machine:
                return False
            log(f"machine {machine}")
            with self.board.changing():
                self._switch(machine, log)
            return True

    def _switch(self, machine, log):
        try:
            r = self.command(f"machine {machine}")
        except PicoError:           # it restarts at once: the link drops or, from the Amiga, just goes silent before the answer
            log("(no answer: it is restarting)")
        else:
            if "switching" not in r or "does not switch" in r:
                raise PicoError(r)
            log(r)
        self.machine = None
        self.close()
        end = time.time() + SWITCH_S
        last = "no answer"
        while time.time() < end:
            try:
                if self.running() == machine:
                    log(f"running: {machine}")
                    return
                last = f"it runs the {self.machine}"
            except PicoError as e:
                last = str(e)
            time.sleep(0.5)
        raise PicoError(f"the {machine} did not start: {last}")

    def _idle(self):
        while True:
            time.sleep(15)
            if self.connected() and time.time() - self.used > IDLE and self.lock.acquire(blocking=False):
                try:
                    self.close()
                except PicoError:
                    pass
                finally:
                    self.lock.release()
