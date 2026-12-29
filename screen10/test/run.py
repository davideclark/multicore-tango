"""Builds and runs the 10" screen's test on this PC (sim/sim.cpp): the firmware's pages, link and lists against a pretended
board, its pages in build/sim/*.png. Needs a g++ and the libraries the firmware's build fetched (build once first)."""
import concurrent.futures, glob, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SCREEN = os.path.dirname(HERE)
ROOT = os.path.dirname(SCREEN)
SMALL = os.path.join(ROOT, "screen")
LVGL = os.path.join(SCREEN, "managed_components", "lvgl__lvgl")
OBJ = os.path.join(SCREEN, "build", "sim-obj")
OUT = os.path.join(SCREEN, "build", "sim")
SIM = os.path.join(HERE, "sim")
gxx = shutil.which("g++") or next(iter(glob.glob(os.path.expandvars(
    r"%LOCALAPPDATA%\Microsoft\WinGet\Packages\*WinLibs*\mingw64\bin\g++.exe"))), None)
if not gxx:
    sys.exit("no g++ found")
env = dict(os.environ, PATH=os.path.dirname(gxx) + os.pathsep + os.environ["PATH"])
WEBP = ["-DHAVE_CONFIG_H", "-DWEBP_SWAP_16BIT_CSP=1"]
INC = ["-I", SIM, "-iquote", os.path.join(SCREEN, "main"), "-I", os.path.join(SCREEN, "main", "arduino"), "-I", LVGL, "-I", os.path.join(SMALL, "lib", "webp"),
       "-I", os.path.join(SMALL, "lib", "webp", "src"), "-I", os.path.join(SCREEN, "managed_components", "bblanchon__arduinojson", "src")]


def compile_one(src):
    o = os.path.join(OBJ, os.path.relpath(src, ROOT).replace(os.sep, "_").replace("/", "_") + ".o")
    library = "managed_components" in src or os.sep + "webp" + os.sep in src
    if library and os.path.exists(o) and os.path.getmtime(o) > max(os.path.getmtime(src), os.path.getmtime(os.path.join(SIM, "lv_conf.h"))):
        return o, 0, ""
    if library:
        cmd = [gxx.replace("g++", "gcc"), "-O2", "-w", *(WEBP if "webp" in src else []), "-DLV_CONF_INCLUDE_SIMPLE", "-I", SIM, "-I", LVGL,
               "-I", os.path.join(SMALL, "lib", "webp")]
    else:
        cmd = [gxx, "-x", "c++", "-std=gnu++20", "-O1", "-w", "-fpermissive", "-DSCREEN_TEST", "-DSCREEN10=1", "-DPICO_BLE_LINK=0", "-DLV_CONF_INCLUDE_SIMPLE",
               "-DARDUINOJSON_ENABLE_ARDUINO_STRING=1", "-DWEBP_SWAP_16BIT_CSP=1", '-DSD_ROOT="card"', "-include", os.path.join(SIM, "idf.h"), *INC]
    r = subprocess.run([*cmd, "-c", src, "-o", o], env=env, cwd=SCREEN, capture_output=True, text=True)
    return o, r.returncode, r.stderr


def main():
    os.makedirs(OBJ, exist_ok=True)
    own = [os.path.join(SCREEN, "main", n) for n in ("shared.cpp", "newsystem.cpp", "catalog.cpp", "picocmd.cpp", "images.cpp", "picofetch.cpp", "picofavs.cpp",
                                                     "akeys.cpp", "libsync.cpp", "pico.c")]
    own += [os.path.join(SMALL, "src", n) for n in ("machines.cpp", "listfiles.cpp", "multisync.cpp", "play.cpp")]
    src = glob.glob(os.path.join(SIM, "*.cpp")) + own + glob.glob(os.path.join(SMALL, "lib", "webp", "src", "*", "*.c"))
    src += glob.glob(os.path.join(LVGL, "src", "**", "*.c"), recursive=True)
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 4) - 2)) as ex:
        done = list(ex.map(compile_one, src))
    for o, code, err in done:
        if code:
            sys.exit(err[:6000])
    exe, objs = os.path.join(OBJ, "sim.exe"), os.path.join(OBJ, "objects.txt")
    with open(objs, "w") as f:
        f.write("\n".join('"%s"' % d[0].replace("\\", "/") for d in done))
    r = subprocess.run([gxx, "@" + objs, "-o", exe], env=env, capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stderr[:6000])
    shutil.rmtree(OUT, ignore_errors=True)
    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        r = subprocess.run([exe, ROOT, tmp], env=env, capture_output=True, text=True, errors="replace")
        quiet = ("libsync:", "play[", "acorn:")
        print("\n".join(l for l in (r.stdout + r.stderr).splitlines() if not l.startswith(quiet)))
        from PIL import Image
        for p in glob.glob(os.path.join(tmp, "*.ppm")):
            Image.open(p).save(os.path.join(OUT, os.path.basename(p)[:-3] + "png"))
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
