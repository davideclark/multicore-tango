"""Which system this launcher is for, and where that system's own files are (docs/first-run-setup-design-2026-11-18.md).

Each system (Pico + Tang + screens) belongs to someone and has its own list of added titles. Per system, in
web/systems/<hostname>/:

  added.json         titles added through the launcher (the starting content is a copy of web/starting-added.json)
  removed.json       library titles taken out through the launcher
  overrides.json     machine chosen per title
  push-pending.json  screens that missed a title
  system.json        {"name": <display name>, "host": <hostname>}, the name as the Pico last gave it

Everything else (the catalogs, media, workbench.json, esp32-ids.json) is shared: an entry number is given once per key,
so it means the same on every system's cards.

An unnamed Pico (amiga-pico, system 1 before it is named) uses the old files straight in web/, so nothing changes for it
until it is named; tools/move_system_data.py then moves them into its folder.
"""
import json
import os
import re
import shutil

from .. import paths

HERE = paths.AMIGA_DATA
SYSTEMS = os.path.join(HERE, "systems")
STARTING = os.path.join(paths.AMIGA_WEB, "starting-added.json")
PER_SYSTEM = ("added.json", "removed.json", "overrides.json", "push-pending.json", "favorites.json",
              "whdload-updated.json")   # slaves updated on this system's games.hdf (tools/whdupdate.py)
UNNAMED_HOST = "amiga-pico"
HOST_RE = re.compile(r"^[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?$")

host = UNNAMED_HOST     # this launcher's system
name = ""               # its display name ("" = unnamed or not known)
folder = HERE           # where its PER_SYSTEM files are


def path(fname):
    """The file's path for this system: PER_SYSTEM files in the system's folder, the rest in web/."""
    return os.path.join(folder if fname in PER_SYSTEM else HERE, fname)


def use(system_host, display_name=""):
    """Work for this system from now on. A named system's folder is made on first use, its added.json a copy of the
    starting content. Returns a line for the log."""
    global host, name, folder
    system_host = system_host.lower()
    if not HOST_RE.match(system_host):
        raise ValueError(f"not a hostname: {system_host!r}")
    host = system_host
    if host == UNNAMED_HOST:
        folder, name = HERE, display_name
        return "system: unnamed (amiga-pico), files in web/"
    folder = os.path.join(SYSTEMS, host)
    made = not os.path.isdir(folder)
    os.makedirs(folder, exist_ok=True)
    added = os.path.join(folder, "added.json")
    if not os.path.exists(added):
        if os.path.exists(STARTING):
            shutil.copyfile(STARTING, added)
        else:
            with open(added, "w", encoding="utf-8") as f:
                f.write("{}\n")
    info_path = os.path.join(folder, "system.json")
    try:
        with open(info_path, encoding="utf-8") as f:
            info = json.load(f)
    except (OSError, ValueError):
        info = {}
    if display_name and info.get("name") != display_name:
        info = {"name": display_name, "host": host}
        with open(info_path, "w", encoding="utf-8") as f:
            json.dump(info, f, indent=1, ensure_ascii=False)
            f.write("\n")
    name = display_name or info.get("name", "")
    return (f"system: {name or host} ({host}), files in launcher/data/amiga/systems/{host}/"
            + (" (new: started from web/starting-added.json)" if made else ""))


def screen_host(suffix):
    """This system's screen of that kind ("10", "c", "r") as the web launcher pushes to it."""
    return f"{'amiga' if host == UNNAMED_HOST else host}-screen-{suffix}.local"
