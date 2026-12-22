#!/usr/bin/env python3
"""Minimal, self-contained BIN -> UF2 converter for RP2040 and RP2350.

Replaces picotool's 'uf2 convert' step, which segfaults when freshly
built from source in this environment. Packs a flat .bin (as produced
by objcopy -Obinary) into 512-byte UF2 blocks starting at the given
flash base address, using the same block layout as Microsoft's
reference uf2conv.py (github.com/microsoft/uf2) and the RP2040 family
ID (0xe48bff56) from its uf2families.json.

For a Pico 2 / Pico 2 W (RP2350) build pass --family rp2350: the UF2 must carry the
RP2350 ARM secure family (0xe48bff59, picotool's "rp2350-arm-s") or the board ignores it.
"""
import struct
import sys

UF2_MAGIC_START0 = 0x0A324655
UF2_MAGIC_START1 = 0x9E5D5157
UF2_MAGIC_END = 0x0AB16F30
RP2040_FAMILY_ID = 0xE48BFF56
FAMILIES = {
    "rp2040": 0xE48BFF56,
    "rp2350": 0xE48BFF59,      # rp2350-arm-s
    "rp2350-arm-s": 0xE48BFF59,
    "rp2350-arm-ns": 0xE48BFF5B,
    "rp2350-riscv": 0xE48BFF5A,
}
FLASH_BASE = 0x10000000


def bin_to_uf2(data: bytes, base_addr: int, family_id: int) -> bytes:
    numblocks = (len(data) + 255) // 256
    out = bytearray()
    for blockno in range(numblocks):
        chunk = data[blockno * 256:(blockno + 1) * 256]
        chunk = chunk + b"\x00" * (256 - len(chunk))
        header = struct.pack(
            "<IIIIIIII",
            UF2_MAGIC_START0, UF2_MAGIC_START1,
            0x2000,  # familyID present flag
            base_addr + blockno * 256,
            256, blockno, numblocks, family_id,
        )
        padding = b"\x00" * (512 - 32 - 256 - 4)
        block = header + chunk + padding + struct.pack("<I", UF2_MAGIC_END)
        assert len(block) == 512
        out += block
    return bytes(out)


def main():
    args = sys.argv[1:]
    family = RP2040_FAMILY_ID
    if "--family" in args:
        i = args.index("--family")
        name = args[i + 1] if i + 1 < len(args) else ""
        if name not in FAMILIES:
            print(f"unknown family '{name}', one of: {', '.join(FAMILIES)}", file=sys.stderr)
            sys.exit(1)
        family = FAMILIES[name]
        del args[i:i + 2]
    if len(args) != 2:
        print(f"usage: {sys.argv[0]} input.bin output.uf2 [--family rp2040|rp2350]", file=sys.stderr)
        sys.exit(1)
    with open(args[0], "rb") as f:
        data = f.read()
    uf2 = bin_to_uf2(data, FLASH_BASE, family)
    with open(args[1], "wb") as f:
        f.write(uf2)
    print(f"Wrote {len(uf2)} bytes ({len(uf2)//512} blocks) to {args[1]} (family 0x{family:08x})")


if __name__ == "__main__":
    main()
