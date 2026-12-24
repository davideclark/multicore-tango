"""Pictures of the title list that aren't on this PC yet, from the card.

The Pico takes 3 FTP connections at once, so one per picture left most of a page blank on a new board. Here one thread
fetches them all over one connection: what was asked for last (what is on the screen) first, again after a failure, and
only while the Amiga runs and no Play or switch is busy. A request doesn't wait for it: Pending, and the page asks again."""
import ftplib
import threading
import time

WAIT = 0.4              # how long a request waits for its picture (a browser has only 6 connections for everything)
FORGET = 30             # a picture nobody asked for since then isn't wanted any more: another page is open
IDLE = 10               # then the connection is given back
REST = 5                # after failures in a row, or while an Acorn runs
MISSING = 120           # how long "not on the card" is believed
ENDS = {b"\xff\xd8": b"\xff\xd9", b"\x89P": b"IEND\xaeB`\x82"}


class Pending(Exception):
    """Not here yet: ask again."""


def whole(data):
    if data[:4] == b"RIFF":                         # WebP: its length is in it
        return len(data) >= 8 + int.from_bytes(data[4:8], "little")
    end = ENDS.get(data[:2])
    return bool(end) and end in data[-64:]          # a few files have some bytes after their end


def read(ftp, path):
    """retrbinary() without its TYPE command before every file (a tenth of a second each here): _work() sends it once."""
    data = bytearray()
    with ftp.transfercmd(f"RETR {path}") as conn:
        while block := conn.recv(65536):
            data += block
    ftp.voidresp()
    return bytes(data)


class Pictures:
    def __init__(self, connect, read, write, busy=lambda: False):
        """connect(): an FTP session, raises RuntimeError when it isn't allowed now; read(ftp, rel) -> bytes;
        write(rel, bytes); busy(): something else needs the board."""
        self.connect, self.read, self.write, self.busy = connect, read, write, busy
        self.cond = threading.Condition()
        self.wanted = {}                            # rel -> when it was last asked for
        self.missing = {}                           # rel -> when the card said it has no such file
        self.cut = {}                               # rel -> how often it came incomplete
        self.done = set()
        self.thread = None

    def get(self, rel):
        """True: it has been written. False: not on the card. Otherwise Pending."""
        with self.cond:
            if time.monotonic() - self.missing.get(rel, -MISSING) < MISSING:
                return False
            self.done.discard(rel)
            self.wanted[rel] = time.monotonic()
            if not self.thread:
                self.thread = threading.Thread(target=self._work, daemon=True)
                self.thread.start()
            self.cond.notify_all()
            self.cond.wait_for(lambda: rel in self.done or rel in self.missing, WAIT)
            if rel in self.done:
                return True
            if rel in self.missing:
                return False
        raise Pending(rel)

    def forget_missing(self):
        """The list changed: what wasn't there may be now."""
        with self.cond:
            self.missing.clear()

    def _next(self):
        with self.cond:
            old = time.monotonic() - FORGET
            self.wanted = {r: t for r, t in self.wanted.items() if t > old}
            if not self.wanted:
                self.cond.wait(IDLE)
            return max(self.wanted, key=self.wanted.get) if self.wanted else None

    def _finish(self, rel, where):
        with self.cond:
            self.wanted.pop(rel, None)
            self.cut.pop(rel, None)
            if where is self.done:
                self.done.add(rel)
            else:
                self.missing[rel] = time.monotonic()
            self.cond.notify_all()

    def _work(self):
        ftp, failures = None, 0

        def close():
            nonlocal ftp
            if ftp:
                ftp.close()
            ftp = None

        while True:
            rel = self._next()
            if self.busy():
                close()                             # Play may be about to restart the Pico
                time.sleep(0.3)
                continue
            if not rel:
                close()
                continue
            try:
                if not ftp:
                    ftp = self.connect()
                    ftp.timeout = 15                # for the data connections too
                    if ftp.sock:
                        ftp.sock.settimeout(15)
                    ftp.voidcmd("TYPE I")
                data = self.read(ftp, rel)
                if not whole(data):
                    self.cut[rel] = self.cut.get(rel, 0) + 1
                    if self.cut[rel] < 3:           # three times the same: the file on the card is like that
                        continue
                self.write(rel, data)
                self._finish(rel, self.done)
                failures = 0
            except ftplib.error_perm as e:
                if str(e).startswith("550"):
                    self._finish(rel, self.missing)
                else:
                    close()
                    time.sleep(REST)
            except (OSError, EOFError, ftplib.Error):
                close()
                failures += 1
                time.sleep(REST if failures > 2 else 0.5)
            except Exception:                       # an Acorn runs, the machine changes, or it is another board
                close()
                time.sleep(REST)
