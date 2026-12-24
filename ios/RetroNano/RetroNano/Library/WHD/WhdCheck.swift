import CryptoKit
import Foundation

/// The quick WHDLoad slave update check from whdload.de's list of its last 500 changes
/// (docs/whdload-update-check-design-2026-12-11.md). Port of tools/whdcheck.py (with the parts of tools/whdslave.py
/// and tools/whdupdate.py it uses) and Android's library/whd/WhdCheck.kt; tests/whdcheck checks they give the same.
enum WhdCheck {
    struct Failure: Error, CustomStringConvertible { var description: String }

    static let changesURL = "https://whdload.de/new500.html"
    static func installURL(_ pkg: String) -> String { "https://whdload.de/games/\(pkg).lha" }
    static let volume = "WHDLAUNCH"
    static let doneFile = "done"
    static let reportsFile = "reports"

    // MARK: - The change list

    private static let lineRx = try! NSRegularExpression(pattern: #"(\d{4}-\d\d-\d\d) [^<]*<a href="games/([^"/]+)\.lha""#,
                                                         options: .caseInsensitive)
    private static let dateRx = try! NSRegularExpression(pattern: #"<LI>(\d{4}-\d\d-\d\d) "#, options: .caseInsensitive)

    private static func groups(_ rx: NSRegularExpression, _ s: String) -> [[String]] {
        let ns = s as NSString
        return rx.matches(in: s, range: NSRange(location: 0, length: ns.length)).map { m in
            (0..<m.numberOfRanges).map { m.range(at: $0).location == NSNotFound ? "" : ns.substring(with: m.range(at: $0)) }
        }
    }

    /// The games/ lines (date, package), newest first, and the oldest date on the page (any line).
    static func changes(_ page: Data) -> (lines: [(String, String)], oldest: String?) {
        let text = String(decoding: page, as: UTF8.self)
        return (groups(lineRx, text).map { ($0[1], $0[2]) }, groups(dateRx, text).map { $0[1] }.min())
    }

    // MARK: - A slave's header (tools/whdslave.py)

    struct SlaveInfo {
        var version: Int
        var currentDir: String
        var info: String
        var sha256: String
    }

    private static func be32(_ b: [UInt8], _ at: Int) throws -> Int {
        guard at >= 0, at + 4 <= b.count else { throw Failure(description: "cut-off executable") }
        return Int(b[at]) << 24 | Int(b[at + 1]) << 16 | Int(b[at + 2]) << 8 | Int(b[at + 3])
    }

    private static func be16(_ b: [UInt8], _ at: Int) -> Int {
        at + 2 <= b.count ? Int(b[at]) << 8 | Int(b[at + 1]) : 0
    }

    private static func code(_ b: [UInt8]) throws -> [UInt8] {
        guard try be32(b, 0) == 0x3F3 else { throw Failure(description: "not an Amiga executable") }
        var at = 4
        while try be32(b, at) != 0 { at += 4 + 4 * (try be32(b, at)) }
        at += 4
        let first = try be32(b, at + 4)
        let last = try be32(b, at + 8)
        at += 12 + 4 * (last - first + 1)
        guard at < b.count else { throw Failure(description: "no code hunk") }
        let kind = try be32(b, at) & 0x3FFF_FFFF
        let size = try be32(b, at + 4) * 4
        guard kind == 0x3E9 else { throw Failure(description: "first hunk is not code") }
        guard at + 8 + size <= b.count else { throw Failure(description: "cut-off executable") }
        return Array(b[(at + 8)..<(at + 8 + size)])
    }

    private static func cstr(_ c: [UInt8], _ rptr: Int) -> String {
        if rptr == 0 || rptr >= c.count { return "" }
        var end = rptr
        while end < c.count, c[end] != 0 { end += 1 }
        return latin1(c[rptr..<end])
    }

    static func sha256(_ b: [UInt8]) -> String {
        SHA256.hash(data: Data(b)).map { String(format: "%02x", $0) }.joined()
    }

    static func slaveInfo(_ b: [UInt8]) throws -> SlaveInfo {
        let c = try code(b)
        guard c.count >= 42, latin1(c[4..<12]) == "WHDLOADS" else { throw Failure(description: "not a WHDLoad slave") }
        let version = be16(c, 12)
        let info = version >= 10 ? cstr(c, be16(c, 40)) : ""
        return SlaveInfo(version: version, currentDir: cstr(c, be16(c, 26)), info: info, sha256: sha256(b))
    }

    /// The slave's own version line ("Version 1.3 (2017-12-24)"), "" if it has none.
    static func release(_ i: SlaveInfo) -> String {
        let text = i.info.replacingOccurrences(of: "\r", with: "\n").replacingOccurrences(of: "\u{FF}", with: "\n")
        for line in text.components(separatedBy: "\n") where line.lowercased().contains("version") {
            return line.trimmingCharacters(in: .whitespaces)
        }
        return ""
    }

    // MARK: - Which release is newer (tools/whdupdate.py)

    private static let verRx = try! NSRegularExpression(pattern: #"version\s+(\d+(?:\.\d+)*)([a-z]?)"#, options: .caseInsensitive)
    private static let yearRx = try! NSRegularExpression(pattern: #"(?<!\d)(19[89]\d|20[0-4]\d)(?!\d)"#)
    private static let year2Rx = try! NSRegularExpression(pattern: #"\d{1,2}[-./][a-zà-ÿ]{3,5}\.?[-./](\d\d)(?!\d)"#,
                                                          options: .caseInsensitive)

    private static func parse(_ release: String) -> (v: [Int]?, s: String, y: Int?) {
        let m = groups(verRx, release).first
        var y = groups(yearRx, release).first.flatMap { Int($0[1]) }
        if y == nil, let yy = groups(year2Rx, release).first.flatMap({ Int($0[1]) }) { y = yy + (yy > 80 ? 1900 : 2000) }
        return (m.map { $0[1].split(separator: ".").compactMap { Int($0) } }, m?[2].lowercased() ?? "", y)
    }

    private static func cmp(_ a: [Int], _ b: [Int]) -> Int {
        for i in 0..<min(a.count, b.count) where a[i] != b[i] { return a[i] < b[i] ? -1 : 1 }
        return a.count == b.count ? 0 : a.count < b.count ? -1 : 1
    }

    /// Is `new` later than `old`? true, false, or nil when it cannot be told.
    static func newer(_ old: String, _ new: String) -> Bool? {
        let o = parse(old), n = parse(new)
        guard let nv = n.v else { return o.v == nil ? nil : false }
        guard let ov = o.v else { return true }
        var c = cmp(nv, ov)
        if c == 0 { c = n.s == o.s ? 0 : n.s < o.s ? -1 : 1 }
        if c != 0 { return c > 0 }
        if let ny = n.y, let oy = o.y, ny != oy { return ny > oy }
        return nil
    }

    // MARK: - The offer for one record

    struct Update {
        var slave: String
        var from: String
        var to: String
        var ok: Bool
        var why: String
        var sha256: String
        var data: [UInt8]
        var readme: [UInt8]?
    }

    /// [slave name lower case: (name, bytes, ReadMe or nil)]: the slaves one folder down in an unpacked install, in
    /// archive order.
    static func slavesOf(_ files: [(String, [UInt8])]) -> [(String, (String, [UInt8], [UInt8]?))] {
        var out = [(String, (String, [UInt8], [UInt8]?))]()
        for (path, data) in files {
            let parts = path.components(separatedBy: "/")
            guard parts.count <= 2, let last = parts.last, last.lowercased().hasSuffix(".slave") else { continue }
            let folder = parts.dropLast().joined(separator: "/")
            let rm = (folder.isEmpty ? "" : "\(folder)/") + "ReadMe"
            let readme = files.first { $0.0 == rm }?.1
            if !out.contains(where: { $0.0 == last.lowercased() }) { out.append((last.lowercased(), (last, data, readme))) }
        }
        return out
    }

    /// The updates `rec`'s game gets from an install: one per slave that differs from the one on games.hdf (or the
    /// one it was last updated to).
    static func offer(_ rec: JSONValue, _ files: [(String, [UInt8])]) throws -> [Update] {
        guard let w = rec["whd"], w.members != nil else { return [] }
        var done = [String: String?]()
        for u in w["updated"]?.array ?? [] where u.members != nil {
            done[(u["slave"]?.string ?? "").lowercased()] = .some(u["to"]?.string)
        }
        let new = slavesOf(files)
        guard let ours = w["slaves"]?.members else { return [] }
        var out = [Update]()
        for (name, cur) in ours where cur.members != nil {
            let key = name.lowercased()
            guard let src = new.first(where: { $0.0 == key })?.1 ?? (ours.count == 1 && new.count == 1 ? new[0].1 : nil) else { continue }
            let i = try slaveInfo(src.1)
            let rel = release(i)
            let doneTo: String? = done[key] ?? nil
            if i.sha256 == cur["sha256"]?.string || doneTo == rel { continue }
            let have = doneTo.flatMap { $0.isEmpty ? nil : $0 } ?? cur["release"]?.string.flatMap { $0.isEmpty ? nil : $0 } ?? ""
            let later = newer(have, rel)
            if later == false { continue }
            let curDir = cur["dir"]?.string ?? ""
            let why: String
            if i.currentDir.caseInsensitiveCompare(curDir) != .orderedSame {
                why = "the new slave wants its data in '\(i.currentDir.isEmpty ? "(the drawer)" : i.currentDir)', "
                    + "the installed one in '\(curDir.isEmpty ? "(the drawer)" : curDir)'"
            } else if later == nil {
                why = "cannot tell from the version lines which one is newer"
            } else {
                why = ""
            }
            out.append(Update(slave: name, from: have.isEmpty ? "older version" : have, to: rel.isEmpty ? "?" : rel,
                              ok: why.isEmpty, why: why, sha256: i.sha256, data: src.1, readme: src.2))
        }
        return out
    }

    // MARK: - The update floppy (tools/whdupdate.py)

    static func diskPath(_ section: String, _ entry: Int) -> String {
        "Launcher/whdupdate/\(section)-\(String(format: "%04d", entry)).adf"
    }

    static func script(_ directory: String, _ updates: [Update], start: (String, [String])?) -> [UInt8] {
        func q(_ s: String) -> String { "\"\(s)\"" }
        var lines = ["; NanoMig: WHDLoad slave update, made by the web launcher (tools/whdupdate.py)", "FailAt 21",
                     "cd \(q("DH1:\(directory)"))", "Echo \(q("Updating the WHDLoad slave in DH1:\(directory) ..."))"]
        for u in updates {
            let s = u.slave
            lines += ["If NOT EXISTS \(q("\(s).old"))", "  Copy \(q(s)) \(q("\(s).old")) CLONE QUIET", "EndIf",
                      "Copy \(q("WHDLAUNCH:new/\(s)")) \(q(s)) CLONE QUIET",
                      "If WARN", "  Echo \(q("*** \(s) could not be copied: the update did not work ***"))",
                      "  Echo \(q("(the old slave is \(s).old)"))", "  Wait 60", "  Quit", "EndIf",
                      "Echo \(q("\(s): \(u.from) -> \(u.to)"))"]
        }
        if updates.contains(where: { $0.readme != nil }) { lines.append("Copy \"WHDLAUNCH:new/ReadMe\" \"ReadMe\" QUIET") }
        let done = updates.map { "\($0.slave): \($0.from) -> \($0.to)" }.joined(separator: "; ")
            .replacingOccurrences(of: "\"", with: "'")
        lines.append("Echo >\(volume):\(doneFile) \(q(done))")
        lines += ["Echo \"Done. The old slave is kept as .old in the drawer.\"", "Wait 4"]
        if let start { lines.append("WHDLoad SLAVE=\(q(start.0))" + start.1.map { " \($0)" }.joined()) }
        return latin1Bytes(lines.joined(separator: "\n") + "\n")
    }

    static func disk(_ directory: String, _ updates: [Update], start: (String, [String])?) throws -> [UInt8] {
        var files: [(String, [UInt8])] = [
            ("launch", script(directory, updates, start: start)),
            (reportsFile, latin1Bytes("This floppy records a finished update in the file 'done' (tools/whdupdate.py).\n")),
        ]
        for u in updates { files.append(("new/\(u.slave)", u.data)) }
        if let r = updates.first(where: { $0.readme != nil })?.readme { files.append(("new/ReadMe", r)) }
        return try Ofs.make(volume: volume, files: files)
    }

    // MARK: - The whole check

    struct Rec {
        var section: String
        var letter: String
        var entry: Int
        var rev: Int
        var record: JSONValue
    }

    struct Offer {
        var rec: Rec
        var newRecord: JSONValue
        var floppy: [UInt8]
        var text: String
    }

    /// `records` of the list, `checked` its system.json whdload.checked, `page` the change list, `get` a download.
    /// Returns the new checked date and the offers.
    static func plan(_ records: [Rec], checked: String, page: Data, get: (String) async throws -> Data,
                     say: (String) -> Void = { _ in }) async throws -> (String, [Offer]) {
        let (lines, oldest) = changes(page)
        if let oldest, oldest > checked {
            throw Failure(description: "whdload.de's list of changes only goes back to \(oldest), the last check was \(checked): "
                          + "use the full check (tools/refresh_whdload_installs.py on the PC)")
        }
        var byPkg = [(String, [Rec])]()
        for r in records {
            guard let w = r.record["whd"], let title = w["title"]?.string else { continue }
            guard let sl = w["slaves"]?.members, !sl.isEmpty, let la = w["launch"]?.array, !la.isEmpty else { continue }
            let k = title.lowercased()
            if let i = byPkg.firstIndex(where: { $0.0 == k }) { byPkg[i].1.append(r) } else { byPkg.append((k, [r])) }
        }
        var wanted = [String]()
        for (date, pkg) in lines where date >= checked && byPkg.contains(where: { $0.0 == pkg.lowercased() })
            && !wanted.contains(where: { $0.lowercased() == pkg.lowercased() }) {
            wanted.append(pkg)
        }
        say("\(lines.count) changes on whdload.de's list; \(wanted.count) since \(checked) for games in the list"
            + (wanted.isEmpty ? "" : ": " + wanted.joined(separator: ", ")))
        var out = [Offer]()
        for pkg in wanted {
            let files = try Lha.unpack([UInt8](try await get(installURL(pkg))))
            for r in byPkg.first(where: { $0.0 == pkg.lowercased() })!.1 {
                let all = try offer(r.record, files)
                for u in all where !u.ok { say("  \(pkg): \(u.slave) \(u.to) not offered: \(u.why)") }
                let ups = all.filter(\.ok)
                guard !ups.isEmpty, let w = r.record["whd"], let x = w["launch"]?.array?.first,
                      let dir = w["dir"]?.string else { continue }
                let args = (x["args"]?.array ?? []).compactMap { v -> String? in
                    if case .string(let s) = v { return s }
                    if case .number(let n) = v { return n }
                    if case .bool(let b) = v { return b ? "true" : "false" }
                    return nil
                }
                let adf = try disk(dir, ups, start: (x["slave"]?.string ?? "", args))
                let update = JSONValue.object([
                    ("adf", .string(diskPath(r.section, r.entry))),
                    ("slaves", .array(ups.map { .object([("slave", .string($0.slave)), ("from", .string($0.from)),
                                                         ("to", .string($0.to))]) })),
                ])
                let text = "\(dir) (\(r.record["title"]?.string ?? "null")): "
                    + ups.map { "\($0.slave) \($0.from) -> \($0.to)" }.joined(separator: ", ")
                out.append(Offer(rec: r, newRecord: r.record.setting("whd", w.setting("update", update)), floppy: adf, text: text))
            }
        }
        let newest = lines.first?.0 ?? checked
        return (max(newest, checked), out)
    }
}
