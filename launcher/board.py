"""The board: the one way every part of the launcher reaches its Pico (telnet; ftp_put.connect asks here first).

An Acorn restarts whenever the Pico uses the SD card, and one machine's settings mean something else on another. So a command
that isn't in HARMLESS goes through only while a machine it is meant for runs (the Amiga unless the caller says otherwise), and
FTP only while the Amiga runs (for the C64's files: or the C64); the rest is refused with AcornRuns.

Which machine runs is asked once per telnet connection: another core restarts the Pico, which ends the connection. Each new
connection also checks the Pico's name, so that a changed IP address can't lead to another board.
"""
import contextlib
import re
import socket
import threading
import time

IAC = 255
IDLE_CLOSE_S = 3.0          # hang up when the session has been silent this long
UPDATE_AWAY_S = 5           # until it has surely left the machine
UPDATE_S = 300              # all cores and ROMs take a minute or two
SWITCH_S = 75               # the Pico restarts, the machine starts, the WiFi joins again
KEEP_S = 2.0                # require() and running() believe an answer this long
MACHINES = {"amiga": "Amiga", "a500": "Amiga 500", "beeb": "BBC Micro", "master": "BBC Master", "electron": "Electron", "atom": "Atom", "c64": "Commodore 64"}
AMIGAS = ("amiga", "a500")     # both Amiga cores: disks, settings and resets work on either (a500: the exact 68000, docs/core-68000.md)
HARMLESS = re.compile(r"(machine( [a-z0-9]+)?|name|version|quiet|wifi status|update( start [0-9]+)?)$")  # none touches the card, or the machine without being asked to


class AcornRuns(RuntimeError):
    """Refused: it needs another machine than the one that runs."""


class Busy(RuntimeError):
    """The board is changing machine."""


class WrongBoard(RuntimeError):
    pass


def strip_telnet(data):
    """Drop IAC option negotiation (IAC verb option) from received bytes."""
    out, i = bytearray(), 0
    while i < len(data):
        if data[i] == IAC:
            i += 3
        else:
            out.append(data[i])
            i += 1
    return out.decode("latin-1")


class Pico:
    """A telnet session, one command at a time. It is opened when a command needs it and closed when the request is done
    (close()) or after IDLE_CLOSE_S of silence, because the Pico serves one client only."""

    def __init__(self, host, name=None, port=23, bluetooth=None):
        """name: the Pico's own host name; any other answer is refused. None: taken from host ("<name>.local")."""
        self.host, self.port = host, port
        self.name = name or (host[:-6] if host.lower().endswith(".local") else None)
        if not self.name:
            raise ValueError("which board? give its name as well as its address")
        self.bluetooth = bluetooth          # its address, for the Acorn side (acorn/pico.py)
        self.sock = None
        self.lock = threading.RLock()
        self.last_use = time.monotonic()
        self.machine = None                 # on this connection
        self.shares = False                 # the Acorn that runs goes on while the Pico uses the card
        self.seen = (None, 0.0)             # the last machine seen, and when
        self.switcher = None                # the thread that is changing the machine
        self.job = threading.Lock()         # held for a whole Play or switch
        self._ip = None
        threading.Thread(target=self._reaper, daemon=True).start()

    # ---- the connection
    def addr(self, fresh=False):
        """The Pico's IP address, looked up once and kept (Windows' mDNS lookup is slow and fails now and then)."""
        if self._ip and not fresh:
            return self._ip
        for attempt in range(3):
            try:
                self._ip = socket.gethostbyname(self.host)
                return self._ip
            except OSError:
                if attempt == 2:
                    if self._ip:
                        return self._ip
                    raise
                time.sleep(1)

    def close(self):
        """Hang up now (end of a request). The next command reconnects by itself."""
        with self.lock:
            self._close()

    def _close(self):
        if self.sock:
            self.sock.close()
        self.sock = self.machine = None

    def _reaper(self):
        while True:
            time.sleep(0.5)
            with self.lock:
                if self.sock and time.monotonic() - self.last_use > IDLE_CLOSE_S:
                    self._close()

    def _connect(self):
        try:
            self.sock = socket.create_connection((self.addr(), self.port), timeout=5)
        except OSError:                                 # perhaps it has a new address
            self.sock = socket.create_connection((self.addr(fresh=True), self.port), timeout=5)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self._read_until_prompt(5)                      # banner
        self._ask("quiet", 5)                           # no console messages in this session's replies
        who = next((l[6:].strip() for l in self._ask("name", 5) if l.startswith("host: ")), "")
        if who.lower() != self.name.lower():
            self._close()
            self._ip = None
            raise WrongBoard(f"{self.host} is {who or 'a Pico without a name'}, not {self.name}: nothing sent")

    def _drain(self):
        """Discard debug-log lines the Pico mirrors after a command's prompt."""
        self.sock.settimeout(0)
        try:
            while True:
                if not self.sock.recv(4096):
                    raise ConnectionError("the Pico closed the connection")
        except (BlockingIOError, socket.timeout):
            pass

    def _read_until_prompt(self, timeout):
        """Everything up to the first prompt; what a command logs can arrive after it."""
        buf, end = bytearray(), time.monotonic() + timeout
        self.sock.settimeout(0.1)
        while time.monotonic() < end:
            try:
                chunk = self.sock.recv(4096)
            except socket.timeout:
                continue
            if not chunk:
                raise ConnectionError("the Pico closed the connection")
            buf += chunk
            text = strip_telnet(buf).replace("\r", "")
            if text.startswith("> "):
                return ""
            cut = text.find("\n> ")
            if cut >= 0:
                return text[:cut]
        raise TimeoutError("no prompt from the Pico")

    def _ask(self, line, timeout):
        self.sock.sendall(line.encode("latin-1") + b"\r\n")
        out = []
        for i, l in enumerate(self._read_until_prompt(timeout).split("\n")):
            if i == 0 and l.startswith(line):           # our own echo
                l = l[len(line):]
            if l.strip():
                out.append(l.strip())
        return out

    # ---- the guard
    def _which(self):
        """The machine that runs, asked once per connection (which must be open)."""
        if not self.machine:
            reply = self._ask("machine", 8)
            m = next((l.split()[1] for l in reply if l.startswith("running: ") and len(l.split()) > 1), None)
            if m not in MACHINES:
                said = " ".join(reply)
                if "did not hand over" in said:
                    raise RuntimeError("The board got stuck while changing machine. Switch its power off and on.")
                if "no acorn-tango core is running" in said:
                    raise RuntimeError("No machine is running on the board. If this stays, switch its power off and on.")
                raise RuntimeError("the Pico doesn't say which machine runs: " + said[:120])
            self.machine = m
            self.shares = any(l.startswith("card shared") for l in reply)
        self.seen = (self.machine, time.monotonic())
        return self.machine

    def _refuse(self, m, need="amiga"):
        raise AcornRuns(f"the {MACHINES[m]} is running; this needs the {MACHINES[need]}")

    def command(self, line, timeout=8, on=AMIGAS):
        """Send one command; the reply's lines. Sent again only when the session was already dead before anything went
        out: a repeated mount or reset is not harmless."""
        if self.switcher and self.switcher != threading.get_ident():
            raise Busy("the board is changing machine")
        with self.lock:
            for attempt in (1, 2):
                try:
                    if not self.sock:
                        self._connect()
                    self._drain()
                    if not HARMLESS.match(line) and self._which() not in on:
                        self._refuse(self.machine, on[0])
                except (OSError, ConnectionError, TimeoutError):
                    self._close()
                    if attempt == 2:
                        raise
                    continue
                try:
                    out = self._ask(line, timeout)
                except (OSError, ConnectionError, TimeoutError):
                    self._close()
                    raise
                self.last_use = time.monotonic()
                return out

    def ok(self, line, timeout=8):
        reply = self.command(line, timeout)
        return not any(l.startswith(("ERROR", "usage")) for l in reply), reply

    def options(self):
        opts = {}
        for word in " ".join(self.command("set")).split():
            if len(word) > 2 and word[1] == "=":
                opts[word[0]] = int(word[2:])
        return opts

    def running(self, fresh=True):
        """The machine that runs. fresh=False: an answer a few seconds old will do."""
        if self.switcher and self.switcher != threading.get_ident():
            raise Busy("the board is changing machine")
        m, when = self.seen
        if not fresh and m and time.monotonic() - when < KEEP_S:
            return m
        with self.lock:
            for attempt in (1, 2):
                try:
                    if not self.sock:
                        self._connect()
                    self._drain()
                    m = self._which()
                    self.last_use = time.monotonic()
                    return m
                except (OSError, ConnectionError, TimeoutError):
                    self._close()
                    if attempt == 2:
                        raise

    def require(self, on):
        """Before every FTP session. A "no" is believed for a moment, so a page full of pictures asks once."""
        m, when = self.seen
        if not (m and m not in on and time.monotonic() - when < KEEP_S):
            m = self.running()
        if m not in on:
            self._refuse(m, on[0])

    def require_card(self, write=False, force=False):
        """Before the card is used for the Acorn list. The Amiga and the C64 always allow it, and an Acorn whose core shares the card;
        the Atom only reading, because a write restarts it. force: the user knows and wants it."""
        m = self.running()
        if m in (*AMIGAS, "c64") or force:
            return
        if not self.shares or (m == "atom" and write):
            raise AcornRuns(f"the {MACHINES[m]} is running, and would restart")

    def card_command(self, line, timeout=30, write=False, force=False):
        self.require_card(write, force)
        return self.command(line, timeout, on=tuple(MACHINES))

    def require_amiga(self):
        self.require(AMIGAS)

    # ---- changing the machine
    @contextlib.contextmanager
    def changing(self):
        """While the machine changes, only this thread may ask the Pico."""
        self.switcher = threading.get_ident()
        self.close()
        try:
            yield
        finally:
            self.seen = (None, 0.0)
            self.switcher = None

    def switch(self, machine, say=lambda line: None):
        """Change to this machine and wait until the Pico, which restarts with it, says it runs. False: it did already."""
        if machine not in MACHINES:
            raise ValueError(f"no machine {machine}")
        before = self.running()
        if before == machine:
            return False
        with self.changing():
            say(f"> machine {machine}")
            try:
                reply = self.command(f"machine {machine}")
                if not any(l.startswith("OK: switching") for l in reply):
                    raise RuntimeError(" ".join(reply) or "no answer to the machine command")
                say(reply[0])
            except (ConnectionError, TimeoutError):
                pass                                    # it restarts at once, sometimes before its answer is out
            end, last = time.monotonic() + SWITCH_S, "no answer"
            while time.monotonic() < end:
                self.close()
                time.sleep(1)
                try:
                    m = self.running()
                    if m == machine:
                        say(f"running: {MACHINES[machine]}")
                        return True
                    last = f"the {MACHINES[m]} is still running"
                except WrongBoard:
                    raise
                except (OSError, RuntimeError) as e:
                    last = str(e)
            raise RuntimeError(f"the {MACHINES[machine]} did not start within {SWITCH_S} s: {last}")

    # ---- updates of the board's flash from the USB stick in it (docs/updates.md)
    def update_info(self):
        """{"installed": number, 0 not known} and what the stick has: {"release", "text", "parts"}, nothing without an update, or
        {"stick": what is wrong with it}. {}: firmware without updates."""
        got = {}
        for l in self.command("update", 15):
            word, _, rest = l.partition(" ")
            if word in ("installed", "release"):
                got[word] = int(rest)
            elif word == "text":
                got["text"] = rest
            elif word == "part":
                got.setdefault("parts", []).append(rest.split()[0])
            elif word == "ERROR:" and "installed" in got and "no stick" not in rest and "no update file" not in rest:
                got["stick"] = rest
        return got

    def update(self, release):
        """Install it and wait until a machine runs again. The board does it alone; in its rescue core it has no WiFi. It comes
        back by itself only when all is written: after a fault its screen says what to do."""
        with self.changing():
            try:
                reply = self.command(f"update start {release}", 15)
                if not any(l.startswith("OK: installing") for l in reply):
                    raise RuntimeError(" ".join(reply).replace("ERROR: ", "") or "no answer to the update command")
            except (ConnectionError, TimeoutError):
                pass                                    # it restarts at once, sometimes before its answer is out
            self.close()
            time.sleep(UPDATE_AWAY_S)
            end = time.monotonic() + UPDATE_S
            while time.monotonic() < end:
                self.close()
                time.sleep(1)
                try:
                    return self.running()
                except WrongBoard:
                    raise
                except (OSError, RuntimeError):
                    pass
            raise RuntimeError("the board has not come back: see what its screen says")
