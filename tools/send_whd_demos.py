"""Puts what tools/prepare_whd_demos.py made on a board's card: the update floppies, the demos' WHDLoad blocks, and takes
the older versions out of the list (their disk files stay). Can be started again: what is there already is left alone.

    python tools/send_whd_demos.py            (Multicore-1, with the Amiga's core running)

The Amiga is held in reset meanwhile: a demo that loads from the same SD card crashed during the first try (2026-12-29).
"""
import io, json, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
from launcher import __main__ as launcher, board  # noqa: E402
from launcher.amiga import ftp_put  # noqa: E402

DATA = os.path.join(ROOT, "launcher", "data", "amiga")
BOARD = "multicore-1"


def main():
    load = lambda n: json.load(open(os.path.join(DATA, n), encoding="utf-8"))
    records, remove = {int(k): v for k, v in load("demo-records.json").items()}, load("demo-remove.json")
    pico = board.Pico(BOARD + ".local")
    pico.bluetooth = launcher.BLUETOOTH[BOARD]
    if f"host: {BOARD}" not in pico.command("name", 5) or pico.running(fresh=True) != "amiga":
        raise SystemExit("not this board, or the Amiga isn't running")
    card = launcher.make(pico)
    if "ERROR" in pico.command("reset hold", 8):
        raise SystemExit("the Amiga can't be held in reset")
    try:
        here = os.path.join(DATA, "card", "Launcher", "whdupdate")
        f = ftp_put.connect(pico.addr())
        for n in sorted(os.listdir(here)):
            data, path = open(os.path.join(here, n), "rb").read(), "Launcher/whdupdate/" + n
            if ftp_put.remote_size(f, path) != len(data):
                f.storbinary(f"STOR {path}", io.BytesIO(data))
            got = io.BytesIO()
            f.retrbinary(f"RETR {path}", got.write)
            if got.getvalue() != data:
                raise SystemExit(f"{path} is not right on the card")
        f.quit()
        print("update floppies on the card and compared", flush=True)
        done = 0
        for sec, letter, entry, rev, rec in list(card.records()):
            w = records.get(entry) if sec == "demos" else None
            if w and "whd" not in rec:
                card.put({**rec, "whd": w}, letter, rev, say=lambda *a: None)
                done += 1
                if done % 20 == 0:
                    print(done, flush=True)
        print(f"{done} records written", flush=True)
        for sec, letter, entry, rev, rec in list(card.records()):
            if sec == "demos" and entry in remove:
                card.remove({"section": sec, "entry": entry, "lib_letter": letter, "lib_rev": rev})
                print("removed", entry, rec["title"], flush=True)
    finally:
        pico.command("reset release", 8)
    pico.close()


if __name__ == "__main__":
    main()
