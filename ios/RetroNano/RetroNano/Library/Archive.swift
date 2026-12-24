import Compression
import Foundation

/// Just enough of .zip and gzip (.adz) to take ADFs out of them (Android uses java.util.zip): stored and deflated
/// entries; deflate through Apple's Compression (its ZLIB is raw DEFLATE).
enum Archive {
    struct Bad: Error, CustomStringConvertible { var description: String }

    /// The files of a .zip: (name with its folders, bytes), directories left out, in the zip's order. `wanted`: only those;
    /// one larger than `most` isn't unpacked but comes as `most` + 1 empty bytes.
    static func unzip(_ d: Data, most: Int = .max, wanted: (String) -> Bool = { _ in true }) throws -> [(String, Data)] {
        let b = [UInt8](d)
        func u16(_ i: Int) -> Int { Int(b[i]) | Int(b[i + 1]) << 8 }
        func u32(_ i: Int) -> Int { u16(i) | u16(i + 2) << 16 }
        // the end of the central directory: its signature, searched from the end (a comment may follow it)
        var eocd = -1
        var i = b.count - 22
        while i >= max(0, b.count - 22 - 65535) {
            if b[i] == 0x50, b[i + 1] == 0x4B, b[i + 2] == 0x05, b[i + 3] == 0x06 { eocd = i; break }
            i -= 1
        }
        guard eocd >= 0 else { throw Bad(description: "not a zip file") }
        let count = u16(eocd + 10)
        var p = u32(eocd + 16)
        var out = [(String, Data)]()
        for _ in 0..<count {
            guard p + 46 <= b.count, u32(p) == 0x0201_4B50 else { throw Bad(description: "the zip's directory is damaged") }
            let method = u16(p + 10)
            let csize = u32(p + 20), usize = u32(p + 24)
            let nlen = u16(p + 28), xlen = u16(p + 30), clen = u16(p + 32)
            guard p + 46 + nlen <= b.count else { throw Bad(description: "the zip's directory is damaged") }
            let local = u32(p + 42)
            let name = String(decoding: b[(p + 46)..<(p + 46 + nlen)], as: UTF8.self)
            p += 46 + nlen + xlen + clen
            if name.hasSuffix("/") || !wanted(name) { continue }
            if usize > most { out.append((name, Data(count: most + 1))); continue }
            guard local + 30 <= b.count, u32(local) == 0x0403_4B50 else { throw Bad(description: "\(name): damaged in the zip") }
            let start = local + 30 + u16(local + 26) + u16(local + 28)
            guard start + csize <= b.count else { throw Bad(description: "\(name): cut short in the zip") }
            let raw = Data(b[start..<(start + csize)])
            switch method {
            case 0: out.append((name, raw))
            case 8: out.append((name, try inflate(raw, size: usize)))
            default: throw Bad(description: "\(name): packed in a way this app can't unpack (method \(method))")
            }
        }
        return out
    }

    /// A gzip file's contents (.adz).
    static func gunzip(_ d: Data) throws -> Data {
        let b = [UInt8](d)
        guard b.count >= 18, b[0] == 0x1F, b[1] == 0x8B, b[2] == 8 else { throw Bad(description: "not a gzip file") }
        let flags = b[3]
        var p = 10
        if flags & 4 != 0 { p += 2 + (Int(b[p]) | Int(b[p + 1]) << 8) }           // FEXTRA
        if flags & 8 != 0 { while p < b.count, b[p] != 0 { p += 1 }; p += 1 }     // FNAME
        if flags & 16 != 0 { while p < b.count, b[p] != 0 { p += 1 }; p += 1 }    // FCOMMENT
        if flags & 2 != 0 { p += 2 }                                               // FHCRC
        let n = b.count
        let size = Int(b[n - 4]) | Int(b[n - 3]) << 8 | Int(b[n - 2]) << 16 | Int(b[n - 1]) << 24
        guard p < n - 8 else { throw Bad(description: "the gzip file is cut short") }
        return try inflate(Data(b[p..<(n - 8)]), size: size)
    }

    /// Raw DEFLATE to exactly `size` bytes.
    static func inflate(_ raw: Data, size: Int) throws -> Data {
        if size == 0 { return Data() }
        var out = Data(count: size)
        let n = out.withUnsafeMutableBytes { dst in
            raw.withUnsafeBytes { src in
                compression_decode_buffer(dst.bindMemory(to: UInt8.self).baseAddress!, size,
                                          src.bindMemory(to: UInt8.self).baseAddress!, raw.count, nil, COMPRESSION_ZLIB)
            }
        }
        guard n == size else { throw Bad(description: "could not unpack (\(n) of \(size) bytes)") }
        return out
    }
}
