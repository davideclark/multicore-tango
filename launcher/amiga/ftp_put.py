#!/usr/bin/env python3
"""Upload a file to the SD card over the Pico's FTP server, resuming after drops.

The Pico's WiFi sometimes aborts long transfers ("426 Transfer aborted").
After a drop this asks the card how much arrived and carries on from there
(REST + STOR, which the Companion's ftpd appends in place), then reads the
file back the same way and compares SHA-256. A file that is mounted on the
Amiga is refused by the server: eject it first.

  python ftp_put.py sd-staging/HDD/system-net.hdf HDD/system-net.hdf
"""
import argparse
import ftplib
import hashlib
import os
import posixpath
import sys
import time

BLOCK = 8192


guard = None            # multicore: the launcher's board guard; it raises while an Acorn runs


def connect(host, check=None):
    """check: asked instead of the guard."""
    if check or guard:
        (check or guard)()
    f = ftplib.FTP()
    f.connect(host, 21, timeout=60)
    f.login("amiga", "x")
    return f


def remote_size(f, path):
    try:
        return f.size(path) or 0
    except ftplib.error_perm:
        return 0                               # not there yet


def put(host, local, remote, retries, progress=None):
    """progress(done, total), if given, is called after every block (the web launcher's job page shows it)."""
    total = os.path.getsize(local)
    for attempt in range(retries):
        try:
            f = connect(host)
            done = remote_size(f, remote) if attempt else 0
            if done > total:
                done = 0                       # something else is there: start again
            with open(local, "rb") as src:
                src.seek(done)
                t0 = time.monotonic()
                sent = done

                def step(block):
                    nonlocal sent
                    sent += len(block)
                    if progress:
                        progress(sent, total)
                # no REST means a fresh file; REST n (n >= 1) appends at n
                f.storbinary(f"STOR {remote}", src, blocksize=BLOCK, callback=step, rest=done or None)
            f.quit()
            if remote_size(connect(host), remote) == total:
                print(f"  uploaded {total} bytes ({(total - done) / 1024 / (time.monotonic() - t0):.0f} KB/s last leg)")
                return
        except (OSError, EOFError, ftplib.Error) as e:
            print(f"  upload interrupted ({e}); resuming", flush=True)
            time.sleep(3)
    sys.exit("upload failed")


def remote_sha256(host, remote, total, retries, progress=None):
    h, got = hashlib.sha256(), 0
    for attempt in range(retries):
        try:
            f = connect(host)
            def take(chunk):
                nonlocal got
                h.update(chunk)
                got += len(chunk)
                if progress:
                    progress(got, total)
            f.retrbinary(f"RETR {remote}", take, blocksize=BLOCK, rest=got or None)
            f.quit()
            if got == total:
                return h.hexdigest()
        except (OSError, EOFError, ftplib.Error) as e:
            print(f"  read-back interrupted at {got} bytes ({e}); resuming", flush=True)
            time.sleep(3)
    sys.exit("read-back failed")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("local")
    ap.add_argument("remote", help="path on the card, e.g. HDD/system-net.hdf")
    ap.add_argument("--host", default="amiga-pico.local")
    ap.add_argument("--retries", type=int, default=50)
    args = ap.parse_args()

    remote = posixpath.join("/", args.remote)
    total = os.path.getsize(args.local)
    print(f"{args.local} -> {remote} ({total} bytes)", flush=True)
    put(args.host, args.local, remote, args.retries)
    with open(args.local, "rb") as f:
        want = hashlib.file_digest(f, "sha256").hexdigest()
    print("verifying", flush=True)
    ok = remote_sha256(args.host, remote, total, args.retries) == want
    print("read back identical" if ok else "READ BACK DIFFERS")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
