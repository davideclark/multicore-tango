import struct, sys
def load(path):
    d = open(path, 'rb').read()
    nseg = d[1]
    off = 24
    segs = []
    for _ in range(nseg):
        addr, size = struct.unpack('<II', d[off:off+8])
        segs.append((addr, off+8, size))
        off += 8 + size
    return d, segs
def v2f(segs, va):
    for a, f, s in segs:
        if a <= va < a + s: return f + va - a
    return None
def table(path):
    d, segs = load(path)
    # find 16-byte entries {cmd=0xE0, data*, bytes=1, delay=0} followed by {0xE1,..., 1, 0}
    res = []
    for a, f, s in segs:
        for o in range(f, f + s - 48, 4):
            c, p, n, dl = struct.unpack('<IIII', d[o:o+16])
            c2, p2, n2, dl2 = struct.unpack('<IIII', d[o+16:o+32])
            c3, p3, n3, dl3 = struct.unpack('<IIII', d[o+32:o+48])
            if (c, n, dl) == (0xE0, 1, 0) and (c2, n2) == (0xE1, 1) and (c3, n3) == (0xE2, 1):
                fo = v2f(segs, p)
                res.append(o)
    out = []
    for o in res:
        ents = []
        i = o
        while True:
            c, p, n, dl = struct.unpack('<IIII', d[i:i+16])
            fo = v2f(segs, p)
            if c > 0xFF or n > 64 or dl > 1000: break
            ents.append((c, (d[fo:fo+n] if fo else b'\0'*n).hex() if n else '', dl))
            i += 16
        out.append((hex(o), ents))
    return out
if __name__ == '__main__':
    for off, ents in table(sys.argv[1]):
        print('table at file offset', off, 'entries', len(ents))
        for e in ents: print('  %02X %-40s %d' % e)
