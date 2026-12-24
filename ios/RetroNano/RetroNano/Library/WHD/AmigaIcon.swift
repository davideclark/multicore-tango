import Foundation

/// The default tool and tooltypes of an Amiga .info icon (OS 1.x-3.1 DiskObject; NewIcons data lives in the tooltypes
/// and is skipped by `whdloadArgs`). Port of tools/amiga_icon.py read() / whdload_args() and Android's AmigaIcon.kt.
enum AmigaIcon {
    struct Icon: Equatable {
        var defaultTool: String?
        var toolTypes: [String]
    }

    private struct Short: Error {}

    private static func u32(_ b: [UInt8], _ o: Int) throws -> Int {
        guard o >= 0, o + 4 <= b.count else { throw Short() }
        return Int(b[o]) << 24 | Int(b[o + 1]) << 16 | Int(b[o + 2]) << 8 | Int(b[o + 3])
    }

    private static func u16(_ b: [UInt8], _ o: Int) throws -> Int {
        guard o >= 0, o + 2 <= b.count else { throw Short() }
        return Int(b[o]) << 8 | Int(b[o + 1])
    }

    private static func image(_ b: [UInt8], _ o: Int) throws -> Int {
        let w = try u16(b, o + 4), h = try u16(b, o + 6), depth = try u16(b, o + 8)
        let hasData = try u32(b, o + 10) != 0
        return o + 20 + (hasData ? ((w + 15) / 16) * 2 * h * depth : 0)
    }

    private static func string(_ b: [UInt8], _ o: Int) throws -> (String, Int) {
        let n = try u32(b, o)
        guard o + 4 + n <= b.count else { throw Short() }
        let raw = b[(o + 4)..<(o + 4 + n)]
        let end = raw.firstIndex(of: 0) ?? raw.endIndex
        return (latin1(raw[raw.startIndex..<end]), o + 4 + n)
    }

    /// The icon's default tool and tooltypes, or nil if it is not an icon (or is cut short).
    static func read(_ b: [UInt8]) -> Icon? {
        guard b.count >= 78, b[0] == 0xE3, b[1] == 0x10 else { return nil }
        do {
            let gadgetRender = try u32(b, 22), selectRender = try u32(b, 26)
            let defaultTool = try u32(b, 50), toolTypes = try u32(b, 54)
            let drawer = try u32(b, 66)
            var o = 78
            if drawer != 0 { o += 56 }
            if gadgetRender != 0 { o = try image(b, o) }
            if selectRender != 0 { o = try image(b, o) }
            var tool: String?
            if defaultTool != 0 { let (s, n) = try string(b, o); tool = s; o = n }
            var tts = [String]()
            if toolTypes != 0 {
                let count = try u32(b, o) / 4 - 1
                o += 4
                for _ in 0..<max(0, count) { let (s, n) = try string(b, o); tts.append(s); o = n }
            }
            return Icon(defaultTool: tool, toolTypes: tts)
        } catch {
            return nil
        }
    }

    /// Tooltypes as WHDLoad command line arguments: comments, disabled "(...)" entries, NewIcon image data and
    /// WHDLoad's own bookkeeping out.
    static func whdloadArgs(_ toolTypes: [String]) -> [String] {
        var out = [String]()
        for raw in toolTypes {
            let t = raw.trimmingCharacters(in: .whitespaces)
            guard let c = t.first, !"(;*".contains(c), !t.hasPrefix("IM1="), !t.hasPrefix("IM2="), !t.contains("DON'T EDIT") else { continue }
            let eq = t.firstIndex(of: "=")
            let key = String(t[..<(eq ?? t.endIndex)]).uppercased()
            if ["SLAVE", "PRELOADSIZE", "CONFIG"].contains(key) { continue }
            if let eq, t.contains(" ") {
                out.append("\(t[..<eq])=\"\(t[t.index(after: eq)...])\"")
            } else {
                out.append(t)
            }
        }
        return out
    }
}
