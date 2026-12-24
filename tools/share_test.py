"""Use the card from the Pico while an Acorn runs (docs/card-format-acorn.md):  python tools/share_test.py <seconds> [read]

Copies a file of random bytes to the card's folder /sharetest over FTP, reads it back and compares, again and again; between, it reads a stretch of
BEEB.MMB twice and compares. "read": only the reading. The machine must go on meanwhile: watch it. Multicore-1 only (its FTP name)."""
import ftplib, hashlib, io, os, sys, time

secs, only_read = int(sys.argv[1]), "read" in sys.argv[2:]
f = ftplib.FTP("multicore-1.local", timeout=20); f.login("amiga", "x"); f.voidcmd("TYPE I")

def get(name, at=0, most=None):
    b = bytearray()
    c = f.transfercmd("RETR " + name, rest=at or None)
    while most is None or len(b) < most:
        d = c.recv(32768)
        if not d: break
        b += d
    c.close()
    try: f.voidresp()
    except ftplib.Error:
        if most is None: raise                      # a stretch: we hang up early, 426 is right
    return bytes(b[:most])

if not only_read:
    try: f.mkd("/sharetest")
    except ftplib.error_perm: pass                  # there already
end, n, wrong, up, down = time.time() + secs, 0, 0, [], []
while time.time() < end:
    if not only_read:
        data = os.urandom(200000 + n % 7 * 511); t = time.time()
        f.storbinary("STOR /sharetest/test.bin", io.BytesIO(data)); up.append(len(data) / (time.time() - t)); t = time.time()
        back = get("/sharetest/test.bin"); down.append(len(back) / (time.time() - t))
        if back != data: wrong += 1; print(f"round {n}: test.bin differs ({len(back)} of {len(data)} bytes)")
    at = 8192 + n * 7919 * 512 % 60000000; t = time.time()
    a, b = get("/BEEB.MMB", at, 150000), get("/BEEB.MMB", at, 150000); down.append(300000 / (time.time() - t))
    if a != b or len(a) != 150000: wrong += 1; print(f"round {n}: BEEB.MMB at {at}: two reads differ")
    n += 1
f.quit()
kb = lambda v: f"{sum(v) / len(v) / 1000:.0f} KB/s" if v else "-"
print(f"{n} rounds, {wrong} wrong; to the card {kb(up)}, from it {kb(down)}")
sys.exit(wrong > 0)
