"""Reading LHA archives (.lha/.lzh) in plain Python: the reference for the phones' readers (Kotlin, Swift), which
have no 7-Zip (docs/whdload-update-check-design-2026-12-11.md).

Methods: -lh0- (stored), -lh5- / -lh6- / -lh7- (the static Huffman ones: WHDLoad installs are -lh5-), -lhd- (a
directory). Header levels 0, 1 and 2. Not -lh1- (the weekly archive's outer files: the PC tool uses hst-imager).

Kept simple on purpose, so the ports stay close: the Huffman codes are canonical (LHA's make_table assigns them in
order of length, then symbol), and decoded one bit at a time.

  python tools/lha.py <archive> [folder]     list it, or unpack it into folder
"""
import os
import struct
import sys

NC = 510            # literals 0..255 and lengths 256..509 (3..256)
NT = 19             # the code-length code
THRESHOLD = 3
METHODS = {"-lh5-": (13, 14, 4), "-lh6-": (15, 16, 5), "-lh7-": (16, 17, 5)}   # dictionary bits, np, pbit


class Error(ValueError):
    pass


def crc16(data, crc=0):
    """CRC-16/ARC, as LHA uses."""
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


class _Bits:
    def __init__(self, data):
        self.data, self.pos = data, 0        # pos in bits

    def get(self, n):
        v = 0
        for _ in range(n):
            byte = self.pos >> 3
            bit = (self.data[byte] >> (7 - (self.pos & 7))) & 1 if byte < len(self.data) else 0
            v = (v << 1) | bit
            self.pos += 1
        return v

    def peek(self, n):
        p = self.pos
        v = self.get(n)
        self.pos = p
        return v


class _Huffman:
    """A canonical code from code lengths; a single symbol when only one is used (no bits read)."""

    def __init__(self, lengths, single=None):
        self.single = single
        self.codes = {}
        code = 0
        for length in range(1, 17):
            for sym, l in enumerate(lengths):
                if l == length:
                    self.codes[(length, code)] = sym
                    code += 1
            code <<= 1

    def read(self, bits):
        if self.single is not None:
            return self.single
        code = 0
        for length in range(1, 17):
            code = (code << 1) | bits.get(1)
            sym = self.codes.get((length, code))
            if sym is not None:
                return sym
        raise Error("bad Huffman code")


def _read_pt_len(bits, nn, nbit, special):
    n = bits.get(nbit)
    if n == 0:
        return _Huffman([0] * nn, single=bits.get(nbit))
    lengths, i = [0] * nn, 0
    while i < n:
        c = bits.get(3)
        if c == 7:
            while bits.get(1):
                c += 1
        lengths[i] = c
        i += 1
        if i == special:
            for _ in range(bits.get(2)):
                lengths[i] = 0
                i += 1
    return _Huffman(lengths)


def _read_c_len(bits, pt):
    n = bits.get(9)
    if n == 0:
        return _Huffman([0] * NC, single=bits.get(9))
    lengths, i = [0] * NC, 0
    while i < n:
        c = pt.read(bits)
        if c <= 2:
            run = 1 if c == 0 else bits.get(4) + 3 if c == 1 else bits.get(9) + 20
            i += run                       # lengths are 0 already
        else:
            lengths[i] = c - 2
            i += 1
    return _Huffman(lengths)


def decode_lh5(data, size, method="-lh5-"):
    """The -lh5-/-lh6-/-lh7- stream `data` unpacked to `size` bytes."""
    dicbit, np_, pbit = METHODS[method]
    bits, out, left = _Bits(data), bytearray(), 0
    c_code = p_code = None
    while len(out) < size:
        if left == 0:
            left = bits.get(16)
            pt = _read_pt_len(bits, NT, 5, 3)
            c_code = _read_c_len(bits, pt)
            p_code = _read_pt_len(bits, np_, pbit, -1)
        left -= 1
        c = c_code.read(bits)
        if c < 256:
            out.append(c)
            continue
        length = c - 256 + THRESHOLD
        p = p_code.read(bits)
        if p > 1:
            p = (1 << (p - 1)) + bits.get(p - 1)
        start = len(out) - p - 1
        if start < 0:
            raise Error("a match before the start of the file")
        for k in range(length):            # may overlap itself
            out.append(out[start + k])
    if len(out) != size:
        raise Error("unpacked to the wrong size")
    return bytes(out)


def _name(raw):
    """A stored path: '\\' or 0xFF separated (header level 2 uses 0xFF), '/' as separator here. Amiga LhA may put a
    file comment after a NUL."""
    raw = raw.split(b"\0")[0].replace(b"\xff", b"/").replace(b"\\", b"/")
    return raw.decode("latin-1")


def entries(archive):
    """[(path, method, packed bytes, size, crc16)] for each member of an archive (bytes)."""
    out, at = [], 0
    while at < len(archive) and archive[at] != 0:
        if at + 22 > len(archive):
            raise Error("cut-off header")
        level = archive[at + 20]
        method = archive[at + 2:at + 7].decode("latin-1")
        packed, size = struct.unpack_from("<II", archive, at + 7)
        if level in (0, 1):
            hsize = archive[at] + 2
            nlen = archive[at + 21]
            name = archive[at + 22:at + 22 + nlen]
            crc = struct.unpack_from("<H", archive, at + 22 + nlen)[0]
            data_at = at + hsize
            if level == 1:                                  # extended headers count in the packed size
                ext = struct.unpack_from("<H", archive, at + hsize - 2)[0]
                dirname = b""
                while ext:
                    kind = archive[data_at]
                    body = archive[data_at + 1:data_at + ext - 2]
                    if kind == 1:
                        name = body
                    elif kind == 2:
                        dirname = body
                    packed -= ext
                    data_at += ext
                    ext = struct.unpack_from("<H", archive, data_at - 2)[0]
                if dirname:
                    name = dirname.rstrip(b"\xff") + b"\xff" + name
        elif level == 2:
            hsize = struct.unpack_from("<H", archive, at)[0]
            crc = struct.unpack_from("<H", archive, at + 21)[0]
            name, dirname = b"", b""
            p = at + 24
            ext = struct.unpack_from("<H", archive, p)[0]
            p += 2
            while ext:
                kind = archive[p]
                body = archive[p + 1:p + ext - 2]
                if kind == 1:
                    name = body
                elif kind == 2:
                    dirname = body
                p += ext
                ext = struct.unpack_from("<H", archive, p - 2)[0]
            if dirname:
                name = dirname.rstrip(b"\xff") + b"\xff" + name
            data_at = at + hsize
        else:
            raise Error(f"header level {level} not supported")
        out.append((_name(name), method, archive[data_at:data_at + packed], size, crc))
        at = data_at + packed
    return out


def unpack(archive):
    """{path: bytes} of the files in an archive (directories left out). Checks each file's CRC."""
    files = {}
    for path, method, packed, size, crc in entries(archive):
        if method == "-lhd-" or path.endswith("/"):
            continue                                   # a folder (some archives store one as an empty -lh0- entry)
        if method == "-lh0-":
            data = packed[:size]
        elif method in METHODS:
            data = decode_lh5(packed, size, method)
        else:
            raise Error(f"{path}: method {method} not supported")
        if crc16(data) != crc:
            raise Error(f"{path}: CRC does not match")
        files[path] = data
    return files


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    data = open(sys.argv[1], "rb").read()
    if len(sys.argv) == 2:
        for path, method, packed, size, _ in entries(data):
            print(f"{method} {size:8} {len(packed):8}  {path}")
    else:
        for path, b in unpack(data).items():
            dest = os.path.join(sys.argv[2], *path.split("/"))
            os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
            with open(dest, "wb") as f:
                f.write(b)
            print(path, len(b))
