"""Point a core's ROM loader at the packed Acorn ROM area: python3 patch_roms.py <core> <mem_tang_20k.vhd, a copy> <flash address>

The settings come from sim/rom_layout.py, which checks them in a simulator."""
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent / "sim"))
import rom_layout

core, path, base = sys.argv[1], pathlib.Path(sys.argv[2]), int(sys.argv[3], 16)
at, length, rom_map = rom_layout.settings()[core]
names = {"beeb": ("user_address_beeb", "user_length_full", "user_rom_map_full"),
         "master": ("user_address_master_full", "user_length_full", "user_rom_map_full")}.get(core, ("user_address", "user_length", "user_rom_map"))
s = path.read_text(encoding="latin-1")
for name, value in zip(names, (f"{base + at:06X}", f"{length:06X}", rom_map)):
    s, n = re.subn(rf'(constant\s+{name}\s*:\s*std_logic_vector\([0-9]+ downto 0\)\s*:=\s*x")[0-9A-Fa-f]+(")', rf"\g<1>{value}\g<2>", s)
    if n != 1:
        sys.exit(f"{path}: {name} found {n} times, not once")
    print(f"  {name} = {value}")
path.write_text(s, encoding="latin-1", newline="\n")
