import Foundation

/// An 880K OFS floppy with a few files and folders (the slave update floppies). Port of tools/ofs.py (which says how
/// the blocks are laid out) and Android's library/whd/Ofs.kt; the same files and date give the same bytes
/// (tests/whdcheck).
enum Ofs {
    private static let block = 512
    private static let blocks = 1760
    private static let root = 880
    private static let bitmap = 881
    private static let ht = 72
    private static let dataSize = block - 24
    private static let tHeader = 2
    private static let tData = 8
    private static let tList = 16
    private static let stRoot = 1
    private static let stUserdir = 2
    private static let stFile = -3

    static func nameHash(_ name: String) -> Int {
        var h = name.unicodeScalars.count
        for ch in name.unicodeScalars {
            let o = Int(ch.value)
            h = (h * 13 + ((97...122).contains(o) ? o - 32 : o)) & 0x7FF
        }
        return h % ht
    }

    /// The bytes of a file in an OFS floppy's root folder (as the Amiga wrote it, e.g. an install's result), or nil if
    /// there is no such file. Follows the hash chain and the data blocks' own chain (tools/ofs.py read_file).
    static func readFile(_ adf: [UInt8], _ name: String) -> [UInt8]? {
        func long(_ b: Int, _ at: Int) -> Int {
            let o = b * block + at
            guard o + 4 <= adf.count else { return 0 }
            return Int(adf[o]) << 24 | Int(adf[o + 1]) << 16 | Int(adf[o + 2]) << 8 | Int(adf[o + 3])
        }
        func signed(_ v: Int) -> Int { Int(Int32(truncatingIfNeeded: v)) }
        func blockName(_ b: Int) -> String {
            let n = Int(adf[b * block + 432])
            return latin1(adf[(b * block + 433)..<(b * block + 433 + min(n, 30))])
        }
        guard adf.count >= blocks * block else { return nil }
        var b = long(root, 24 + 4 * nameHash(name))
        var seen = Set<Int>()
        while (1..<blocks).contains(b), seen.insert(b).inserted {
            if blockName(b).caseInsensitiveCompare(name) == .orderedSame {
                guard signed(long(b, 508)) == stFile else { return nil }
                let size = long(b, 324)
                var out = [UInt8]()
                var d = long(b, 16)
                var chain = Set<Int>()
                while (1..<blocks).contains(d), out.count < size, chain.insert(d).inserted {
                    let n = min(long(d, 12), dataSize)
                    out += adf[(d * block + 24)..<(d * block + 24 + n)]
                    d = long(d, 16)
                }
                return Array(out.prefix(size))
            }
            b = long(b, 496)                         // next in the hash chain
        }
        return nil
    }

    private struct Disk {
        var img = [UInt8](repeating: 0, count: Ofs.blocks * Ofs.block)
        var free: [Int] = Array((Ofs.root + 2)..<Ofs.blocks) + Array(2..<Ofs.root)
        var next = 0
        var used = [Int]()

        mutating func alloc() throws -> Int {
            guard next < free.count else { throw TitleListWriter.Problem(description: "the floppy is full") }
            let b = free[next]
            next += 1
            used.append(b)
            return b
        }

        mutating func long(_ b: Int, _ at: Int, _ v: Int) {
            let p = b * Ofs.block + at
            let u = UInt32(truncatingIfNeeded: v)
            img[p] = UInt8(u >> 24); img[p + 1] = UInt8((u >> 16) & 0xFF)
            img[p + 2] = UInt8((u >> 8) & 0xFF); img[p + 3] = UInt8(u & 0xFF)
        }

        func get(_ b: Int, _ at: Int) -> Int {
            let p = b * Ofs.block + at
            return Int(img[p]) << 24 | Int(img[p + 1]) << 16 | Int(img[p + 2]) << 8 | Int(img[p + 3])
        }

        mutating func name(_ b: Int, _ name: String) {
            let raw = Array(latin1Bytes(name).prefix(30))
            img[b * Ofs.block + 432] = UInt8(raw.count)
            for (i, c) in raw.enumerated() { img[b * Ofs.block + 433 + i] = c }
        }

        mutating func stamp(_ b: Int, _ at: Int, _ days: Int) {
            long(b, at, days); long(b, at + 4, 0); long(b, at + 8, 0)
        }

        mutating func checksum(_ b: Int, _ at: Int = 20) {
            long(b, at, 0)
            var s: UInt32 = 0
            for i in 0..<128 { s = s &+ UInt32(get(b, i * 4)) }
            long(b, at, Int(0 &- s))
        }

        mutating func link(_ parent: Int, _ b: Int, _ name: String) {
            let slot = 24 + 4 * Ofs.nameHash(name)
            var cur = get(parent, slot)
            if cur == 0 { long(parent, slot, b); return }
            while get(cur, 496) != 0 { cur = get(cur, 496) }
            long(cur, 496, b)
        }
    }

    /// Days from 1978-01-01 to `date` (y, m, d), in the proleptic Gregorian calendar.
    static func days(_ y: Int, _ m: Int, _ d: Int) -> Int {
        func civil(_ y: Int, _ m: Int, _ d: Int) -> Int {       // days from 1970-01-01 (H. Hinnant)
            let y = m <= 2 ? y - 1 : y
            let era = (y >= 0 ? y : y - 399) / 400
            let yoe = y - era * 400
            let doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1
            let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy
            return era * 146097 + doe - 719468
        }
        return civil(y, m, d) - civil(1978, 1, 1)
    }

    /// `files`: (path "a/b/name", bytes); folders made as needed, in that order. `date` (y, m, d) for every stamp.
    static func make(volume: String, files: [(String, [UInt8])], date: (Int, Int, Int) = (2026, 1, 1)) throws -> [UInt8] {
        let days = days(date.0, date.1, date.2)
        var d = Disk()
        d.img[0] = UInt8(ascii: "D"); d.img[1] = UInt8(ascii: "O"); d.img[2] = UInt8(ascii: "S")
        d.long(0, 8, root)
        d.long(root, 0, tHeader)
        d.long(root, 12, ht)
        d.long(root, 312, -1)
        d.long(root, 316, bitmap)
        d.stamp(root, 420, days)
        d.name(root, volume)
        d.stamp(root, 472, days)
        d.stamp(root, 484, days)
        d.long(root, 508, stRoot)
        var dirs = ["": root]

        func split(_ path: String) -> (String, String) {
            guard let i = path.lastIndex(of: "/") else { return ("", path) }
            return (String(path[..<i]), String(path[path.index(after: i)...]))
        }

        func folder(_ path: String) throws -> Int {
            if let b = dirs[path] { return b }
            let (parentPath, name) = split(path)
            let parent = try folder(parentPath)
            let b = try d.alloc()
            d.long(b, 0, tHeader)
            d.long(b, 4, b)
            d.stamp(b, 420, days)
            d.name(b, name)
            d.long(b, 500, parent)
            d.long(b, 508, stUserdir)
            d.link(parent, b, name)
            dirs[path] = b
            return b
        }

        for (path, data) in files {
            let (dir, name) = split(path)
            let parent = try folder(dir)
            let head = try d.alloc()
            let n = (data.count + dataSize - 1) / dataSize
            var tables = [head]
            var blocksOf = [Int]()
            for i in 0..<n {
                if i != 0, i % ht == 0 { tables.append(try d.alloc()) }
                blocksOf.append(try d.alloc())
            }
            for (i, b) in blocksOf.enumerated() {
                let from = i * dataSize
                let len = min(dataSize, data.count - from)
                d.long(b, 0, tData)
                d.long(b, 4, head)
                d.long(b, 8, i + 1)
                d.long(b, 12, len)
                d.long(b, 16, i + 1 < n ? blocksOf[i + 1] : 0)
                for k in 0..<len { d.img[b * block + 24 + k] = data[from + k] }
                d.checksum(b)
            }
            for (t, tb) in tables.enumerated() {
                let mine = Array(blocksOf[min(blocksOf.count, t * ht)..<min(blocksOf.count, (t + 1) * ht)])
                for (k, b) in mine.enumerated() { d.long(tb, 308 - 4 * k, b) }
                d.long(tb, 0, t == 0 ? tHeader : tList)
                d.long(tb, 4, tb)
                d.long(tb, 8, mine.count)
                d.long(tb, 16, !mine.isEmpty && t == 0 ? mine[0] : 0)
                d.long(tb, 504, t + 1 < tables.count ? tables[t + 1] : 0)
                d.long(tb, 508, stFile)
                if t != 0 { d.long(tb, 500, head) }
            }
            d.long(head, 324, data.count)
            d.stamp(head, 420, days)
            d.name(head, name)
            d.long(head, 500, parent)
            d.link(parent, head, name)
        }
        for b in [root] + d.used {
            let type = d.get(b, 0)
            if type == tHeader || type == tList { d.checksum(b) }
        }
        let used = Set([0, 1, root, bitmap] + d.used)
        for blk in 2..<blocks where !used.contains(blk) {
            let bit = blk - 2
            let at = 4 + (bit / 32) * 4
            d.long(bitmap, at, d.get(bitmap, at) | (1 << (bit % 32)))
        }
        d.checksum(bitmap, 0)
        return d.img
    }
}
