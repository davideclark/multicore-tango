import Foundation

/// The master title list on the Tang's card (docs/master-title-list-design-2026-12-07.md, "As built"):
/// `Launcher/library/` holds `version.txt`, `system.json` and one letter file per section and folder
/// (`games/A.txt`), each line `<entry> TAB <rev> TAB <record>`. The Pico alone writes it; this phone keeps a copy.
/// The same rules as the web launcher (web/cardlib.py), the screens (esp32/src/libsync.cpp) and Android
/// (library/TitleList.kt).
enum TitleList {
    static let remote = "Launcher/library"
    /// The sections in the order the pages show them.
    static let sections: [(id: String, name: String)] =
        [("workbench", "Workbench"), ("games", "Games"), ("demos", "Demos"), ("utils", "Utilities")]
    /// The Acorn list beside it, in the same format (docs/card-format-acorn.md); "disks" shows only those marked "more".
    static let acornRemote = "Launcher/acorn"
    static let acornSections: [(id: String, name: String)] =
        [("beeb", "Beeb games"), ("electron", "Electron games"), ("atom", "Atom"), ("disks", "Demos, magazines and more")]
    static func isAcorn(_ section: String) -> Bool { acornSections.contains { $0.id == section } }

    static func isKey(_ k: String) -> Bool {
        let p = k.split(separator: "/", omittingEmptySubsequences: false)
        guard p.count == 2, sections.contains(where: { $0.id == p[0] }) || isAcorn(String(p[0])), p[1].count == 1,
              let c = p[1].unicodeScalars.first else { return false }
        return ("0"..."9").contains(c) || ("A"..."Z").contains(c) || c == "_"
    }

    /// `version.txt`: the list's version, each letter file's version (in the file's order), and the `system` line
    /// (0 if none).
    struct Versions: Equatable {
        var top: Int
        var keys: [(String, Int)]
        var system: Int

        static let none = Versions(top: 0, keys: [], system: 0)

        static func == (a: Versions, b: Versions) -> Bool {
            a.top == b.top && a.system == b.system && a.keys.map(\.0) == b.keys.map(\.0) && a.keys.map(\.1) == b.keys.map(\.1)
        }

        func version(of key: String) -> Int? { keys.first { $0.0 == key }?.1 }

        var text: String {
            var s = "\(top)\n"
            for (k, v) in keys { s += "\(k) \(v)\n" }
            if system > 0 { s += "system \(system)\n" }
            return s
        }

        static func parse(_ text: String) -> Versions {
            let lines = text.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline)
            let top = lines.first.flatMap { Int($0.trimmingCharacters(in: .whitespaces)) } ?? 0
            var keys = [(String, Int)]()
            var system = 0
            for l in lines.dropFirst() {
                let p = l.split(whereSeparator: \.isWhitespace)
                guard p.count == 2, let v = Int(p[1]) else { continue }
                let k = String(p[0])
                if k == "system" { system = v } else if isKey(k) {
                    if let i = keys.firstIndex(where: { $0.0 == k }) { keys[i].1 = v } else { keys.append((k, v)) }
                }
            }
            return Versions(top: top, keys: keys, system: system)
        }
    }

    /// One line of a letter file.
    struct Line: Equatable {
        var entry: Int
        var rev: Int
        var json: String
        var text: String { "\(entry)\t\(rev)\t\(json)" }
        func record() throws -> JSONValue { try JSONValue.parse(json) }
    }

    static func parseLetterFile(_ text: String) -> [Line] {
        // "\r\n" is one Character in Swift: split on either
        text.split(omittingEmptySubsequences: true, whereSeparator: { $0 == "\n" || $0 == "\r\n" }).compactMap { l in
            guard let a = l.firstIndex(of: "\t") else { return nil }
            let rest = l[l.index(after: a)...]
            guard let b = rest.firstIndex(of: "\t"), let entry = Int(l[..<a]), let rev = Int(rest[..<b]) else { return nil }
            return Line(entry: entry, rev: rev, json: String(rest[rest.index(after: b)...]))
        }
    }

    /// entry -> its record's "media" as text, for one letter file.
    static func mediaOf(_ text: String) -> [Int: String] {
        var out = [Int: String]()
        for l in parseLetterFile(text) { out[l.entry] = (try? l.record())?["media"]?.compact ?? "" }
        return out
    }

    /// Titles whose pictures were replaced: in both and their "media" differs (a replaced picture keeps its file
    /// names; the record's "stamp" changes). A title only moving letter file is not one.
    static func picturesChanged(before: [Int: String], after: [Int: String]) -> [Int] {
        after.filter { e, m in before[e] != nil && before[e] != m }.map(\.key).sorted()
    }

    /// A letter file with one title's line replaced, added at the end (as the Pico does) or, `line` nil, left out.
    static func replaceLine(_ text: String, entry: Int, line: String?) -> String {
        var out = [String]()
        var done = false
        for l in text.split(omittingEmptySubsequences: true, whereSeparator: { $0 == "\n" || $0 == "\r\n" }).map(String.init) {
            if l.split(separator: "\t", maxSplits: 1).first.map(String.init) == String(entry) {
                if let line, !done { out.append(line) }
                done = true
            } else {
                out.append(l)
            }
        }
        if let line, !done { out.append(line) }
        return out.map { $0 + "\n" }.joined()
    }

    /// The letter file a title is in: its folder (0, A..Z), "_" for none (tools/librecord.py letter()).
    static func letter(_ folder: String?) -> String {
        let f = (folder ?? "").uppercased()
        guard f.count == 1, let c = f.unicodeScalars.first else { return "_" }
        return ("0"..."9").contains(c) || ("A"..."Z").contains(c) ? f : "_"
    }

    /// A title's own folder of pictures on the card, relative to `Launcher/library/`.
    static func mediaDir(_ section: String, _ entry: Int) -> String {
        "media/\(section)/\(String(format: "%02d", entry / 100))/\(entry)"
    }
}

/// The list's `system.json`: the system's name, its machines, Kickstarts and Play WHDLoad's machine.
struct SystemInfo: Equatable {
    var name: String?
    var host: String?
    /// The machines in the order they are offered.
    var profiles: [String]
    /// Each machine's `set` letters (T cpu, Z turbo, C chipset, K kickstart, Y chip, X slow, Q fast).
    var machines: [String: [String: Int]]
    var whd: CatalogIndex.WHDMachine?

    static let none = SystemInfo(name: nil, host: nil, profiles: [], machines: [:], whd: nil)

    static func parse(_ text: String) throws -> SystemInfo {
        let o = try JSONValue.parse(text)
        var defs = [String: [String: Int]]()
        var defOrder = [String]()
        for (name, v) in o["machines"]?.members ?? [] {
            guard let m = v.members else { continue }
            var letters = [String: Int]()
            for (k, x) in m { if let n = x.int { letters[k] = n } }
            defs[name] = letters
            defOrder.append(name)
        }
        // the order: "profiles" where it names a machine, then any other machine
        let listed = (o["profiles"]?.array ?? []).compactMap(\.string)
        let order = listed.filter { defs[$0] != nil } + defOrder.filter { !listed.contains($0) }
        var whd: CatalogIndex.WHDMachine?
        if let w = o["whd"], w.members != nil {
            var opts = [String: Int]()
            for (k, x) in w["options"]?.members ?? [] { if let n = x.int { opts[k] = n } }
            whd = CatalogIndex.WHDMachine(workbench: w["workbench"]?.string ?? "", profile: w["profile"]?.string ?? "A1200",
                                          options: w["options"] == nil ? nil : opts,
                                          hdd: (w["hdd"]?.array ?? []).compactMap(\.string),
                                          adf: w["adf"]?.string ?? "Launcher/whdlaunch.adf")
        }
        return SystemInfo(name: o["system"]?.string, host: o["host"]?.string, profiles: order, machines: defs, whd: whd)
    }
}

extension CatalogTitle {
    /// A line of the list as a title for the pages and Play.
    static func fromLine(section: String, letter: String, line: TitleList.Line) throws -> CatalogTitle {
        var t = try JSONDecoder().decode(CatalogTitle.self, from: Data(line.json.utf8))
        t.section = section
        t.entry = line.entry
        if t.key.isEmpty { t.key = "\(t.folder ?? "")/\(t.title)" }
        let dir = TitleList.mediaDir(section, line.entry)
        let files = t.media?.phoneFiles ?? []
        let pack = t.media?.phone
        /// The phone-size picture: its own file (a title added later), else its place in the letter's bundle.
        func picture(_ kind: String, _ has: String?) -> String? {
            if files.contains("\(kind)-phone.jpg") { return "\(dir)/\(kind)-phone.jpg" }
            if pack != nil, has != nil {
                return TitleList.isAcorn(section) ? "\(section)/\(line.entry)/\(kind)-phone.jpg" : "media/\(section)/\(line.entry)/\(kind).jpg"
            }
            return nil
        }
        t.cover = picture("cover", t.media?.cover)
        t.shot = picture("shot", t.media?.shot)
        t.pack = pack
        t.libLetter = letter
        t.libRev = line.rev
        t.recordText = line.json
        return t
    }

    /// Tests and new titles: from a record.
    static func fromRecord(_ section: String, _ letter: String, _ entry: Int, _ rev: Int, _ rec: JSONValue) throws -> CatalogTitle {
        try fromLine(section: section, letter: letter, line: TitleList.Line(entry: entry, rev: rev, json: rec.compact))
    }

    /// The record as the list has it, to change and put back.
    var record: JSONValue? { recordText.flatMap { try? JSONValue.parse($0) } }
}
