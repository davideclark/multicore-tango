"""How an Acorn title is started, and a disk's part of its record on the card (docs/card-format-acorn.md).

The special cases are worked out here once, when the first list is made or a disk is added. The records then hold ready lines, so no
launcher needs to know them."""
from . import library

# Programs whose line 0 must not run, and what to do instead. Airlift's line 0 runs INIT, a fast loader that reads the disk
# with OSWORD &7F after taking FILEV; MMFS answers OSWORD &7F only while FILEV is its own, so every load after that came
# back empty ("Bad program" after the title page). Without INIT, MMFS loads the files; AIR4 restores FSCV from where INIT
# would have kept it (&12CF), so that is set first. Checked on Acorn-1 by the user, 2026-12-21.
SKIP_LINE_0 = {(196, "$.AIRLIFT"): "?&12CF=?&21E:?&12D0=?&21F"}

# Disks whose programs re-initialise the filing system ROMs (OSBYTE &8F, service call 2) and then *DISC. After a power-up
# or hard Break (the launcher's full reset or Ctrl+Break), MMFS's service 2 marks a pending reset, and the *DISC then puts
# the card's default disks back in the drives: the next *LOAD finds nothing and the game hangs (Cholo, going through a
# door; checked on Acorn-1 2026-12-21). *FX253,0 makes the last Break a soft one, so MMFS keeps the inserted disks.
# Found by scanning the collection for that call: 121 (Cholo), 604 (Pipe Mania, Electron: not tried), 119 (Firetrack: its
# first level works without it, but it makes the call again later in its code, so it gets it too).
SOFT_BREAK_DISKS = {119, 121, 604}


def typed(commands):
    """One BASIC line: keys typed while a *DIN reads the card get lost, so separate lines need long pauses between them."""
    return ":".join(f'OS."{x[1:]}"' if x.startswith("*") else x for x in commands)


def file_page(load):
    """PAGE for a BASIC file picked from a disk: where it was saved from, if that is a sensible address."""
    return load if load & 0xFF == 0 and 0xE00 <= load <= 0x7000 else 0x1900


def insert(disk):
    """The commands that put a disk in. A second side goes in drive 2 with the first side in drive 0, as on a real double-sided disk."""
    n, first, second = disk["n"], disk.get("first"), disk.get("second")
    if first is not None:
        lines = [f"*DIN 0 {first}", f"*DIN 2 {n}", "*DRIVE 2"]
    else:
        lines = [f"*DIN 0 {n}"] + ([f"*DIN 2 {second}"] if second is not None else [])
    return lines + (["*FX253,0"] if n in SOFT_BREAK_DISKS else [])


def start_lines(disk, program=None, how=None, page=None, machine=None):
    """What to type to start something, and whether Shift+Break follows."""
    lines, boot = start_commands(disk, program, how, page)
    if boot and machine == "electron":
        # what Shift+Break would do, without relying on the Electron to notice Shift (Elite on 912 ended at the prompt)
        lines, boot = lines + [{1: "*LOAD !BOOT", 2: "*RUN !BOOT", 3: "*EXEC !BOOT"}[disk["opt"]]], False
    return [typed(lines)], boot


def start_commands(disk, program, how, page):
    lines, n, first = insert(disk), disk["n"], disk.get("first")
    if program:
        name = f":{0 if first is None else 2}.{program}"
        # PAGE as the disks' menus do: machine code behind a BASIC program is called at fixed addresses. Short forms: less to type
        set_page = f"PA.=&{page:X}" if page else ""
        if how == "chain" and (n, program) in SKIP_LINE_0:
            # loaded at PAGE, TOP set (*LOAD doesn't), line 0 made a REM, then RUN
            top = page + next(x for x in disk["files"] if x["name"] == program)["size"]
            return lines + [SKIP_LINE_0[(n, program)], set_page, f"*LOAD {name} {page:X}",
                            f"?&12=&{top & 0xFF:X}:?&13=&{top >> 8:X}:?&{page + 4:X}=&F4:RUN"], False
        if how == "chain":
            return lines + [f'{set_page}:CH."{name}"' if page else f'CH."{name}"'], False
        lines = lines + ([set_page] if page else [])
        return lines + [f"*EXEC {name}" if how == "exec" else f"*RUN {name}"], False
    if disk["opt"] and first is None:
        return lines, True
    return lines + ["*EXEC !BOOT" if has_boot(disk) else "*CAT"], False


def has_boot(disk):
    return any(f["name"].upper() == "$.!BOOT" for f in disk["files"])


def letter(section, title, disk):
    """The letter file; a disk's is its hundreds: 360 -> 3, 1022 -> A."""
    if section == "disks":
        return "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[disk // 100]
    c = library.Library.title_letter(title)
    return "0" if c == "0-9" else c


def starts(disk, program=None, how=None, page=None):
    """{"start"}, and {"start_electron"} where that differs."""
    def one(machine):
        lines, boot = start_lines(disk, program, how, page, machine)
        return {"type": lines, **({"shift": True} if boot else {})}
    a, b = one(None), one("electron")
    return {"start": a, **({"start_electron": b} if b != a else {})}


def disk_fields(disk):
    """What a `disks` record has beside the usual fields."""
    out = {"name": disk["name"], "opt": disk["opt"]}
    for side in ("first", "second"):
        if disk.get(side) is not None:
            out[side] = disk[side]
    out.update(insert=typed(insert(disk)), drive=0 if disk.get("first") is None else 2, files=[])
    for f in disk["files"]:
        item = [f["name"], f["size"], f["load"], f["exec"], int(bool(f["basic"]))]
        if f["basic"] and (disk["n"], f["name"]) in SKIP_LINE_0:
            item.append(start_lines(disk, f["name"], "chain", file_page(f["load"]))[0][0])
        out["files"].append(item)
    return {**out, **starts(disk)}


# ---- what a launcher does with a record
def file_runs(item):
    return bool(item[4]) or 0x100 <= item[3] < 0x8000


def file_line(record, name):
    """The line that starts one file of a disk (docs/card-format-acorn.md, "Disks")."""
    item = next((x for x in record["files"] if x[0] == name), None)
    if item is None:
        raise ValueError("no such file")
    if len(item) > 5:
        return item[5]
    name = f':{record["drive"]}.{name}'
    return f'{record["insert"]}:' + (f'PA.=&{file_page(item[2]):X}:CH."{name}"' if item[4] else f'OS."RUN {name}"')
