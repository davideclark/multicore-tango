import Foundation

/// Reading LHA archives: -lh0- (stored), -lh5-/-lh6-/-lh7-, -lhd- (a folder); header levels 0, 1, 2.
/// Port of tools/lha.py (the reference; tests/whdcheck checks both) and Android's library/whd/Lha.kt. The Huffman
/// codes are canonical and read one bit at a time, as there.
enum Lha {
    struct Failure: Error, CustomStringConvertible { var description: String }

    struct Entry {
        var path: String
        var method: String
        var packed: [UInt8]
        var size: Int
        var crc: Int
    }

    private static let nc = 510
    private static let nt = 19
    private static let threshold = 3
    /// dictionary bits, np, pbit
    private static let methods: [String: (Int, Int, Int)] = ["-lh5-": (13, 14, 4), "-lh6-": (15, 16, 5), "-lh7-": (16, 17, 5)]

    static func crc16(_ data: [UInt8]) -> Int {
        var crc = 0
        for b in data {
            crc ^= Int(b)
            for _ in 0..<8 { crc = crc & 1 != 0 ? (crc >> 1) ^ 0xA001 : crc >> 1 }
        }
        return crc
    }

    private final class Bits {
        let data: [UInt8]
        var pos = 0
        init(_ data: [UInt8]) { self.data = data }
        func get(_ n: Int) -> Int {
            var v = 0
            for _ in 0..<n {
                let byte = pos >> 3
                let bit = byte < data.count ? (Int(data[byte]) >> (7 - (pos & 7))) & 1 : 0
                v = (v << 1) | bit
                pos += 1
            }
            return v
        }
    }

    private struct Huffman {
        private var codes: [Int: Int] = [:]
        let single: Int?

        init(_ lengths: [Int], single: Int? = nil) {
            self.single = single
            var code = 0
            for length in 1...16 {
                for sym in lengths.indices where lengths[sym] == length {
                    codes[(length << 32) | code] = sym
                    code += 1
                }
                code <<= 1
            }
        }

        func read(_ bits: Bits) throws -> Int {
            if let single { return single }
            var code = 0
            for length in 1...16 {
                code = (code << 1) | bits.get(1)
                if let s = codes[(length << 32) | code] { return s }
            }
            throw Failure(description: "bad Huffman code")
        }
    }

    private static func readPtLen(_ bits: Bits, _ nn: Int, _ nbit: Int, _ special: Int) -> Huffman {
        let n = bits.get(nbit)
        if n == 0 { return Huffman([Int](repeating: 0, count: nn), single: bits.get(nbit)) }
        var lengths = [Int](repeating: 0, count: max(nn, n + 3))
        var i = 0
        while i < n {
            var c = bits.get(3)
            if c == 7 { while bits.get(1) == 1 { c += 1 } }
            lengths[i] = c
            i += 1
            if i == special { for _ in 0..<bits.get(2) { lengths[i] = 0; i += 1 } }
        }
        return Huffman(Array(lengths.prefix(nn)))
    }

    private static func readCLen(_ bits: Bits, _ pt: Huffman) throws -> Huffman {
        let n = bits.get(9)
        if n == 0 { return Huffman([Int](repeating: 0, count: nc), single: bits.get(9)) }
        var lengths = [Int](repeating: 0, count: nc)
        var i = 0
        while i < n {
            let c = try pt.read(bits)
            if c <= 2 {
                i += c == 0 ? 1 : c == 1 ? bits.get(4) + 3 : bits.get(9) + 20
            } else {
                guard i < nc else { throw Failure(description: "bad code lengths") }
                lengths[i] = c - 2
                i += 1
            }
        }
        return Huffman(lengths)
    }

    static func decode(_ data: [UInt8], size: Int, method: String) throws -> [UInt8] {
        guard let (_, np, pbit) = methods[method] else { throw Failure(description: "method \(method) not supported") }
        let bits = Bits(data)
        var out = [UInt8](repeating: 0, count: size)
        var n = 0
        var left = 0
        var cCode: Huffman?
        var pCode: Huffman?
        while n < size {
            if left == 0 {
                left = bits.get(16)
                let pt = readPtLen(bits, nt, 5, 3)
                cCode = try readCLen(bits, pt)
                pCode = readPtLen(bits, np, pbit, -1)
            }
            left -= 1
            let c = try cCode!.read(bits)
            if c < 256 { out[n] = UInt8(c); n += 1; continue }
            let length = c - 256 + threshold
            var p = try pCode!.read(bits)
            if p > 1 { p = (1 << (p - 1)) + bits.get(p - 1) }
            let start = n - p - 1
            guard start >= 0 else { throw Failure(description: "a match before the start of the file") }
            for k in 0..<length {
                guard n < size else { throw Failure(description: "unpacked to the wrong size") }
                out[n] = out[start + k]
                n += 1
            }
        }
        return out
    }

    private static func u16(_ b: [UInt8], _ at: Int) throws -> Int {
        guard at >= 0, at + 2 <= b.count else { throw Failure(description: "cut-off header") }
        return Int(b[at]) | (Int(b[at + 1]) << 8)
    }

    private static func u32(_ b: [UInt8], _ at: Int) throws -> Int {
        try u16(b, at) | (try u16(b, at + 2) << 16)
    }

    private static func slice(_ b: [UInt8], _ from: Int, _ to: Int) throws -> [UInt8] {
        guard from >= 0, from <= to, to <= b.count else { throw Failure(description: "cut-off header") }
        return Array(b[from..<to])
    }

    private static func name(_ raw: [UInt8]) -> String {
        let cut = raw.firstIndex(of: 0) ?? raw.count
        return latin1(raw[..<cut].map { $0 == 0xFF || $0 == UInt8(ascii: "\\") ? UInt8(ascii: "/") : $0 })
    }

    private static func join(_ dir: [UInt8], _ name: [UInt8]) -> [UInt8] {
        var end = dir.count
        while end > 0, dir[end - 1] == 0xFF { end -= 1 }
        return Array(dir[..<end]) + [0xFF] + name
    }

    static func entries(_ archive: [UInt8]) throws -> [Entry] {
        var out = [Entry]()
        var at = 0
        while at < archive.count, archive[at] != 0 {
            guard at + 22 <= archive.count else { throw Failure(description: "cut-off header") }
            let level = Int(Int8(bitPattern: archive[at + 20]))
            let method = latin1(archive[(at + 2)..<(at + 7)])
            var packed = try u32(archive, at + 7)
            let size = try u32(archive, at + 11)
            var nameRaw: [UInt8]
            let crc: Int
            var dataAt: Int
            switch level {
            case 0, 1:
                let hsize = Int(archive[at]) + 2
                let nlen = Int(archive[at + 21])
                nameRaw = try slice(archive, at + 22, at + 22 + nlen)
                crc = try u16(archive, at + 22 + nlen)
                dataAt = at + hsize
                if level == 1 {
                    var ext = try u16(archive, at + hsize - 2)
                    var dir = [UInt8]()
                    while ext != 0 {
                        guard dataAt < archive.count else { throw Failure(description: "cut-off header") }
                        let kind = archive[dataAt]
                        let body = try slice(archive, dataAt + 1, dataAt + ext - 2)
                        if kind == 1 { nameRaw = body } else if kind == 2 { dir = body }
                        packed -= ext
                        dataAt += ext
                        ext = try u16(archive, dataAt - 2)
                    }
                    if !dir.isEmpty { nameRaw = join(dir, nameRaw) }
                }
            case 2:
                let hsize = try u16(archive, at)
                crc = try u16(archive, at + 21)
                nameRaw = []
                var dir = [UInt8]()
                var p = at + 24
                var ext = try u16(archive, p)
                p += 2
                while ext != 0 {
                    guard p < archive.count else { throw Failure(description: "cut-off header") }
                    let kind = archive[p]
                    let body = try slice(archive, p + 1, p + ext - 2)
                    if kind == 1 { nameRaw = body } else if kind == 2 { dir = body }
                    p += ext
                    ext = try u16(archive, p - 2)
                }
                if !dir.isEmpty { nameRaw = join(dir, nameRaw) }
                dataAt = at + hsize
            default:
                throw Failure(description: "header level \(level) not supported")
            }
            guard packed >= 0, dataAt <= archive.count else { throw Failure(description: "cut-off header") }
            out.append(Entry(path: name(nameRaw), method: method,
                             packed: Array(archive[dataAt..<min(archive.count, dataAt + packed)]), size: size, crc: crc))
            at = dataAt + packed
        }
        return out
    }

    /// The files as (path, bytes), in archive order (folders left out); each file's CRC checked.
    static func unpack(_ archive: [UInt8]) throws -> [(String, [UInt8])] {
        var files = [(String, [UInt8])]()
        for e in try entries(archive) {
            if e.path.hasSuffix("/") { continue }        // a folder (some archives store one as an empty -lh0- entry)
            let data: [UInt8]
            switch e.method {
            case "-lhd-": continue
            case "-lh0-":
                guard e.size <= e.packed.count else { throw Failure(description: "\(e.path): cut off") }
                data = Array(e.packed[..<e.size])
            case let m where methods[m] != nil: data = try decode(e.packed, size: e.size, method: m)
            default: throw Failure(description: "\(e.path): method \(e.method) not supported")
            }
            guard crc16(data) == e.crc else { throw Failure(description: "\(e.path): CRC does not match") }
            if let i = files.firstIndex(where: { $0.0 == e.path }) { files[i].1 = data } else { files.append((e.path, data)) }
        }
        return files
    }
}

/// ISO-8859-1: each byte is the character of the same number.
func latin1<S: Sequence>(_ bytes: S) -> String where S.Element == UInt8 {
    String(String.UnicodeScalarView(bytes.map { Unicode.Scalar($0) }))
}

/// ISO-8859-1 bytes of `s` (a character above 255 becomes "?").
func latin1Bytes(_ s: String) -> [UInt8] {
    s.unicodeScalars.map { $0.value < 256 ? UInt8($0.value) : UInt8(ascii: "?") }
}
