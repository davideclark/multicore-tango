"""The multicore launcher (docs/launcher.md). From the repo's folder:

  python -m launcher [--pico multicore-1.local] [--port 8090] [--lan]

/ has a button per system, /amiga/, /acorn/ and /c64/ are their launchers. One board (board.py) serves them all.
"""
import argparse
import json
import os
import socket
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from . import board, paths
from .acorn import cardlist as acorn_card, server as acorn
from .c64 import server as c64
from .amiga import cardlib, ftp_put, server as amiga, sysdata

# the first page's buttons, in order; a new system is a line here and a part in ROUTES
SYSTEMS = [{"name": "Amiga", "path": "/amiga/", "logo": "/logos/amiga.svg", "color": "#0055aa", "about": "Games, demos, Workbench"},
           {"name": "Acorn", "path": "/acorn/", "logo": "/logos/acorn.svg", "color": "#1f8f50", "about": "BBC Micro, Master, Electron, Atom"},
           {"name": "Commodore 64", "path": "/c64/", "logo": "/logos/c64.svg", "color": "#6a45c0", "about": "Cartridges and disks"}]
ROUTES = {"amiga": amiga.Handler, "acorn": acorn.Handler, "c64": c64.Handler}
BLUETOOTH = {"multicore-1": "2C:CF:67:EC:51:B0"}           # the boards this launcher may type on; never a search by name


class Handler(BaseHTTPRequestHandler):
    pico = None
    name = ""
    updating = {"state": "none"}        # the last update started here: none, running, done, failed

    def _json(self, code, body):
        self._body(code, json.dumps(body).encode(), "application/json")

    def _body(self, code, data, kind):
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _part(self):
        """The part of the launcher this address belongs to, as a handler that sees its own addresses; None: ours."""
        first, slash, rest = self.path[1:].partition("/")
        part = ROUTES.get(first)
        if not part or not slash:
            return None
        h = part.__new__(part)              # the same request, answered by that part's code
        h.__dict__.update(self.__dict__)
        h.path = "/" + rest
        return h

    def do_GET(self):
        h = self._part()
        if h:
            return h.do_GET()
        path = self.path.partition("?")[0]
        if path == "/":
            with open(os.path.join(paths.HERE, "index.html"), "rb") as f:
                return self._body(200, f.read(), "text/html; charset=utf-8")
        if path in [s["logo"] for s in SYSTEMS]:
            with open(paths.DATA + path if os.path.exists(paths.DATA + path) else paths.HERE + path, "rb") as f:
                return self._body(200, f.read(), "image/svg+xml")
        if path[1:] in ROUTES:
            self.send_response(302)
            self.send_header("Location", path + "/")
            self.send_header("Content-Length", "0")
            return self.end_headers()
        if path == "/api/systems":
            return self._json(200, {"name": self.name, "systems": SYSTEMS})
        if path == "/api/board":
            try:
                return self._json(200, {"machine": board.MACHINES[self.pico.running(fresh=False)]})
            except board.Busy:
                return self._json(200, {"switching": True})
            except Exception as e:
                return self._json(200, {"error": str(e)})
        if path == "/api/update":
            if Handler.updating["state"] == "running":
                return self._json(200, Handler.updating)
            if self.pico.job.locked():                  # the page asks every few seconds: not in the way of Play
                return self._json(200, {"error": "busy"})
            try:
                return self._json(200, self.pico.update_info())
            except Exception as e:
                return self._json(200, {"error": str(e)})
        if path == "/api/update/state":
            return self._json(200, Handler.updating)
        self._json(404, {"error": "not found"})

    def do_POST(self):
        h = self._part()
        if h:
            return h.do_POST()
        if self.path == "/api/update":
            return self._update()
        self._json(404, {"error": "not found"})

    def _update(self):
        """Start the update whose release the page showed; it goes on in the background."""
        try:
            if self.headers.get_content_type() != "application/json":      # another site's form can't send this
                raise ValueError
            release = int(json.loads(self.rfile.read(int(self.headers["Content-Length"])))["release"])
        except (ValueError, KeyError, TypeError):
            return self._json(400, {"error": "which release?"})
        if not self.pico.job.acquire(blocking=False):
            return self._json(409, {"error": "the board is busy with something else"})
        Handler.updating = {"state": "running", "release": release}

        def work():
            try:
                m = self.pico.update(release)
                Handler.updating = {"state": "done", "release": release, "machine": board.MACHINES[m]}
            except Exception as e:
                Handler.updating = {"state": "failed", "release": release, "error": str(e)}
            finally:
                self.pico.job.release()
        threading.Thread(target=work, daemon=True).start()
        self._json(200, Handler.updating)

    def log_message(self, fmt, *args):
        pass


class Server6(ThreadingHTTPServer):
    """The IPv6 side: a browser on Windows tries "localhost" there first, and waits before it tries IPv4."""
    address_family = socket.AF_INET6

    def server_bind(self):
        self.socket.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
        super().server_bind()


def make(pico, settle_ms=1500):
    """Everything set up for this board; the caller starts the server."""
    name = ""
    try:
        name = next((l[6:] for l in pico.command("name", 5) if l.startswith("name: ")), "")
    except (OSError, RuntimeError) as e:
        print(f"the board doesn't answer yet: {e}")
    print(sysdata.use(pico.name, name))
    ftp_put.guard = pico.require_amiga
    card = cardlib.CardLib(pico, sysdata.host)
    try:
        card.sync()
    except Exception as e:
        print(f"title list: the copy on this PC ({e})")
    pico.close()
    amiga.Handler.launcher = amiga.Launcher(pico, card, settle_ms)
    amiga.Handler.adder = amiga.addtitle.Adder(amiga.Handler.launcher)
    acorn.Handler.launcher = acorn.Launcher(pico, acorn_card.AcornCard(pico, sysdata.host))
    c64.Handler.launcher = c64.Launcher(pico)
    Handler.pico, Handler.name = pico, sysdata.name or pico.name
    return card


def main():
    ap = argparse.ArgumentParser(prog="python -m launcher", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pico", default="multicore-1.local", help="the board's name on the network, or an IP address with --name")
    ap.add_argument("--name", help="the board's host name (multicore-1), when --pico is an IP address")
    ap.add_argument("--port", type=int, default=8090)
    ap.add_argument("--lan", action="store_true", help="listen on the network, not just this PC")
    args = ap.parse_args()
    pico = board.Pico(args.pico, args.name)
    pico.bluetooth = BLUETOOTH.get(pico.name.lower())
    if not pico.bluetooth:
        ap.error(f"{pico.name}: no Bluetooth address known (BLUETOOTH in launcher/__main__.py)")
    card = make(pico)
    threading.Thread(target=card.backup, daemon=True).start()
    server = ThreadingHTTPServer(("0.0.0.0" if args.lan else "127.0.0.1", args.port), Handler)
    try:
        threading.Thread(target=Server6(("::" if args.lan else "::1", args.port), Handler).serve_forever, daemon=True).start()
    except OSError as e:
        print(f"no IPv6 ({e}): pages may load slowly")
    print(f"{amiga.Handler.launcher.count} Amiga and {len(acorn.Handler.launcher.card.titles)} Acorn titles: http://{socket.gethostname() if args.lan else 'localhost'}:{args.port}/", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
