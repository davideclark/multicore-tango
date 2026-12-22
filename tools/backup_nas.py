"""Copy what is only on this PC (not in git) to the NAS, with the whole repo as a git bundle, and compare every file.

  python tools/backup_nas.py [folder]     default: //DS1621plus/Development/multicore-tango
Files changed since the last run are replaced; nothing on the NAS is ever deleted. Copyrighted ROMs and disks are among
them: they belong on the NAS only, never on GitHub."""
import concurrent.futures
import hashlib
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FOLDERS = ("firmware", "backups", "fpga/out", "launcher/data")
SKIP = {"multi_disk_image.img"}     # 1.8 GB; acorn-tango has the original, and added disks are on the card too


def sha(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def one(job):
    src, dst = job
    want = sha(src)
    if os.path.exists(dst) and os.path.getsize(dst) == os.path.getsize(src) and sha(dst) == want:
        return "same"
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst + ".new")
    if sha(dst + ".new") != want:
        return f"DIFFERS {src}"
    os.replace(dst + ".new", dst)
    return "copied"


def main():
    to = sys.argv[1] if len(sys.argv) > 1 else "//DS1621plus/Development/multicore-tango"
    os.makedirs(to, exist_ok=True)
    bundle = os.path.join(ROOT, "backups", "multicore-tango.bundle")
    subprocess.run(["git", "-C", ROOT, "bundle", "create", "-q", bundle, "--all"], check=True)
    jobs = [(os.path.join(d, n), os.path.join(to, os.path.relpath(os.path.join(d, n), ROOT)))
            for top in FOLDERS for d, _, names in os.walk(os.path.join(ROOT, top)) for n in names if n not in SKIP]
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        results = list(pool.map(one, jobs))
    bad = [r for r in results if r.startswith("DIFFERS")]
    print(f"{len(jobs)} files, {sum(os.path.getsize(s) for s, _ in jobs) / 1e6:.0f} MB: {results.count('copied')} copied, "
          f"{results.count('same')} already there, {len(bad)} wrong")
    print(*bad, sep="\n")
    sys.exit(bool(bad))


if __name__ == "__main__":
    main()
