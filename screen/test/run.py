"""Builds and runs the screen's tests on this PC. Needs a g++ and the libraries PlatformIO fetched (build once first).
rules_test: the rules against the Android app's cases. sim: the whole firmware against a pretended board, its pages in
.pio/sim/*.png. Usage: python screen/test/run.py [rules|sim]"""
import concurrent.futures, glob, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SCREEN = os.path.dirname(HERE)
ROOT = os.path.dirname(SCREEN)
LIBS = os.path.join(SCREEN, ".pio", "libdeps", "jc3248w535")
OBJ = os.path.join(SCREEN, ".pio", "sim-obj")
OUT = os.path.join(SCREEN, ".pio", "sim")
CORE = os.path.expanduser("~/.platformio/packages/framework-arduinoespressif32/cores/esp32")
gxx = shutil.which("g++") or next(iter(glob.glob(os.path.expandvars(
    r"%LOCALAPPDATA%\Microsoft\WinGet\Packages\*WinLibs*\mingw64\bin\g++.exe"))), None)
if not gxx:
    sys.exit("no g++ found")
env = dict(os.environ, PATH=os.path.dirname(gxx) + os.pathsep + os.environ["PATH"])
INC = ["-I", os.path.join(LIBS, "ArduinoJson", "src")]


def rules():
    exe = os.path.join(OBJ, "rules_test.exe")
    subprocess.run([gxx, "-std=gnu++17", "-O1", "-Wall", *INC, os.path.join(HERE, "rules_test.cpp"), "-o", exe], check=True, env=env)
    return subprocess.run([exe, ROOT], env=env).returncode


def compile_one(src):
    c = src.endswith(".c")
    o = os.path.join(OBJ, os.path.relpath(src, ROOT).replace(os.sep, "_").replace("/", "_") + ".o")
    sim = os.path.join(HERE, "sim")
    flags = ["-O1", "-w", "-DHAVE_CONFIG_H", "-DWEBP_SWAP_16BIT_CSP=1", "-I", os.path.join(SCREEN, "lib", "webp")] if c else [
        "-std=gnu++17", "-O1", "-w", "-fpermissive", "-DBOARD_JC3248W535", "-DARDUINOJSON_ENABLE_ARDUINO_STRING=1", "-DARDUINOJSON_ENABLE_PROGMEM=0", "-DARDUINOJSON_ENABLE_ARDUINO_STREAM=0",
        "-DARDUINOJSON_ENABLE_ARDUINO_PRINT=0", "-I", sim, *INC,
        "-I", os.path.join(SCREEN, "lib", "webp", "src"), "-I", os.path.join(SCREEN, "lib", "webp"), "-I", CORE,
        "-I", os.path.join(LIBS, "GFX Library for Arduino", "src", "font")]
    r = subprocess.run([gxx.replace("g++", "gcc") if c else gxx, "-c", *flags, src, "-o", o], env=env, cwd=SCREEN, capture_output=True, text=True)
    return o, r.returncode, r.stderr


def sim():
    skip = {"ui.cpp", "blelink.cpp", "board_jc3248w535.cpp", "ftpget.cpp", "touch.cpp", "upload.cpp", "wifinet.cpp"}
    src = [f for f in glob.glob(os.path.join(SCREEN, "src", "*.cpp")) if os.path.basename(f) not in skip]
    src += glob.glob(os.path.join(HERE, "sim", "*.cpp")) + glob.glob(os.path.join(SCREEN, "lib", "webp", "src", "*", "*.c")) + [shutil.copy(os.path.join(CORE, "WString.cpp"), OBJ)]   # a copy: beside it lies the real Arduino.h
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 4) - 2)) as ex:
        done = list(ex.map(compile_one, src))
    for o, code, err in done:
        if code:
            sys.exit(err[:6000])
    exe = os.path.join(OBJ, "sim.exe")
    subprocess.run([gxx, *[d[0] for d in done], "-o", exe], check=True, env=env)
    shutil.rmtree(OUT, ignore_errors=True)
    with tempfile.TemporaryDirectory() as tmp:
        code = subprocess.run([exe, ROOT, tmp, OUT], env=env, cwd=SCREEN).returncode
    try:
        from PIL import Image
        for p in glob.glob(os.path.join(OUT, "*.ppm")):
            Image.open(p).save(p[:-3] + "png")
            os.remove(p)
    except ImportError:
        pass
    return code


if __name__ == "__main__":
    os.makedirs(OBJ, exist_ok=True)
    which = sys.argv[1:] or ["rules", "sim"]
    with concurrent.futures.ThreadPoolExecutor(2) as ex:
        codes = list(ex.map(lambda w: {"rules": rules, "sim": sim}[w](), which))
    sys.exit(any(codes))
