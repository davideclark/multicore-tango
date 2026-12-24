import Foundation

/// The disk collection BEEB.MMB: parts of 511 disks, each an 8 KB table and the disks (the web launcher's mmb.py, adddisk.py).
@MainActor
protocol Mmb {
    var size: Int { get }
    func read(_ at: Int, _ n: Int) async throws -> [UInt8]
    func write(_ at: Int, _ data: [UInt8]) async throws
}

struct DiskProblem: Error, CustomStringConvertible { var description: String }

/// A regular expression as the web launcher and Android write them.
struct Pattern: @unchecked Sendable {
    private let re: NSRegularExpression
    init(_ pattern: String, ignoreCase: Bool = false) {
        re = try! NSRegularExpression(pattern: pattern, options: ignoreCase ? [.caseInsensitive] : [])
    }
    private func all(_ s: String) -> NSRange { NSRange(location: 0, length: (s as NSString).length) }
    func isIn(_ s: String) -> Bool { re.firstMatch(in: s, range: all(s)) != nil }
    func count(_ s: String) -> Int { re.numberOfMatches(in: s, range: all(s)) }
    func matches(_ s: String) -> [String] { re.matches(in: s, range: all(s)).map { (s as NSString).substring(with: $0.range) } }
    func replace(_ s: String, _ with: String) -> String {
        re.stringByReplacingMatches(in: s, range: all(s), withTemplate: NSRegularExpression.escapedTemplate(for: with))
    }
    /// The groups when the pattern fits all of `s`.
    func whole(_ s: String) -> [String]? {
        guard let m = re.firstMatch(in: s, range: all(s)), m.range == all(s) else { return nil }
        return (0..<m.numberOfRanges).map { m.range(at: $0).location == NSNotFound ? "" : (s as NSString).substring(with: m.range(at: $0)) }
    }
}

/// DFS disk images: what is on one, how it starts, and which slot of the collection it can have (Android's
/// library/AcornDisk.kt). No network in here.
enum AcornDisk {
    static let disk = 200 * 1024
    static let part = 0x2000 + 511 * disk
    private static let track = 2560
    private static let free: Set<UInt8> = [0xF0, 0xFF]
    private static let formatted: Set<UInt8> = [0x00, 0x0F]

    struct File { var name: String; var size: Int; var load: Int; var exec: Int; var at: Int; var basic: Bool }
    struct Catalogue { var title = ""; var opt = 0; var files: [File] = [] }

    /// One side in its slot; `first`/`second`: the other side's number.
    struct Side {
        let n: Int
        let name: String
        let bytes: [UInt8]
        let first: Int?
        let second: Int?
        let catalogue: Catalogue
        init(_ n: Int, _ name: String, _ bytes: [UInt8], first: Int? = nil, second: Int? = nil) {
            self.n = n; self.name = name; self.bytes = bytes; self.first = first; self.second = second
            catalogue = AcornDisk.catalogue(bytes)
        }
    }

    private static func text<S: Sequence>(_ b: S) -> String where S.Element == UInt8 {
        var s = String.UnicodeScalarView()
        for x in b { s.append(Unicode.Scalar(x)) }
        return String(s)
    }

    // MARK: - The image

    static func catalogue(_ side: [UInt8]) -> Catalogue {
        guard side.count >= 512 else { return Catalogue() }
        func u(_ i: Int) -> Int { Int(side[i]) }
        let count = u(256 + 5)
        if count & 7 != 0 || count > 31 * 8 { return Catalogue() }
        let files = (0..<count / 8).map { i -> File in
            let n = 8 + 8 * i
            let d = 256 + 8 + 8 * i
            let hi = u(d + 6)
            var name = side[n..<n + 7].map { $0 & 0x7F }
            while let l = name.last, l == 32 || (9...13).contains(l) || (28...31).contains(l) { name.removeLast() }
            let at = (u(d + 7) | (hi & 3) << 8) * 256
            let basic = at + 4 <= side.count && u(at) == 0x0D && u(at + 1) < 0x80 && u(at + 3) >= 4
            return File(name: text([side[n + 7] & 0x7F]) + "." + text(name), size: u(d + 4) | u(d + 5) << 8 | (hi >> 4 & 3) << 16,
                        load: u(d) | u(d + 1) << 8, exec: u(d + 2) | u(d + 3) << 8, at: at, basic: basic)
        }
        let title = (side[0..<8] + side[256..<260]).map { $0 & 0x7F }.prefix { $0 != 0 }
        return Catalogue(title: text(title).trimmingCharacters(in: .whitespacesAndNewlines), opt: u(256 + 6) >> 4 & 3, files: files)
    }

    private static func ext(_ file: String) -> String {
        file.lastIndex(of: ".").map { file[file.index(after: $0)...].lowercased() } ?? ""
    }

    /// The side(s) of an .ssd or .dsd, each padded to a whole disk.
    static func sides(_ file: String, _ data: [UInt8]) throws -> [[UInt8]] {
        let out: [[UInt8]]
        switch ext(file) {
        case "ssd":
            if data.count > disk { throw DiskProblem(description: "\(file): \(data.count) bytes, more than a disk holds (\(disk))") }
            out = [data + [UInt8](repeating: 0, count: disk - data.count)]
        case "dsd":
            if data.count > 2 * disk { throw DiskProblem(description: "\(file): \(data.count) bytes, more than two sides hold") }
            var s = [[UInt8]](repeating: [UInt8](repeating: 0, count: disk), count: 2)
            for at in stride(from: 0, to: data.count, by: track) {
                let t = at / track
                let piece = data[at..<min(data.count, at + track)]
                s[t % 2].replaceSubrange(t / 2 * track..<t / 2 * track + piece.count, with: piece)
            }
            out = s
        default: throw DiskProblem(description: "\(file): not an .ssd or .dsd")
        }
        if catalogue(out[0]).files.isEmpty, out[0][0..<512].allSatisfy({ $0 == 0 }) {
            throw DiskProblem(description: "\(file): no DFS catalogue on it")
        }
        return out
    }

    private static let notPrintable = Pattern("[^ -~]")
    private static let spaces = Pattern(" +")
    static func clean(_ name: String) -> String {
        spaces.replace(notPrintable.replace(name, "").trimmingCharacters(in: .whitespaces), " ")
    }

    /// The disk's own title, else the file's name.
    static func defaultName(_ file: String, _ side: [UInt8]) -> String {
        let t = catalogue(side).title
        if !t.isEmpty { return clean(t) }
        let name = file.split(separator: "/").last.map(String.init) ?? file
        return clean(name.lastIndex(of: ".").map { String(name[..<$0]) } ?? name)
    }

    // MARK: - The slots

    static func entryAt(_ n: Int) -> Int { n / 511 * part + 16 + 16 * (n % 511) }
    static func diskAt(_ n: Int) -> Int { n / 511 * part + 0x2000 + n % 511 * disk }
    static func entry(_ name: String) -> [UInt8] {
        let b = name.unicodeScalars.prefix(12).map { UInt8(truncatingIfNeeded: $0.value) }
        return b + [UInt8](repeating: 0, count: 15 - b.count) + [0x0F]
    }
    /// Only whole parts: a slot must lie inside the file.
    @MainActor
    static func tables(_ m: Mmb) async throws -> [[UInt8]] {
        var out = [[UInt8]]()
        for i in 0..<min(16, m.size / part) { out.append(try await m.read(i * part, 0x2000)) }
        return out
    }
    private static func state(_ tabs: [[UInt8]], _ n: Int) -> UInt8 { tabs[n / 511][16 + 16 * (n % 511) + 15] }

    /// The first free slot, or pair of slots: Beeb and Master below 511, Electron from 511 on. A pair only where MMFS's rule
    /// for the second side holds.
    static func choose(_ tabs: [[UInt8]], _ count: Int, electron: Bool, taken: Set<Int>) throws -> Int {
        let total = tabs.count * 511
        var n = electron ? 511 : 1
        let hi = electron ? total : min(511, total)
        while n <= hi - count {
            if (0..<count).allSatisfy({ free.contains(state(tabs, n + $0)) && !taken.contains(n + $0) }),
               count == 1 || (20...766).contains(n) && !(299...352).contains(n) { return n }
            n += 1
        }
        throw DiskProblem(description: "no \(count == 2 ? "pair of free slots" : "free slot") for the \(electron ? "Electron" : "BBC Micro")")
    }

    static func plan(_ file: String, _ data: [UInt8], electron: Bool, name: String?, tabs: [[UInt8]], taken: Set<Int>) throws -> [Side] {
        let s = try sides(file, data)
        let own = name.map(clean) ?? ""
        let nm = own.isEmpty ? defaultName(file, s[0]) : own
        if nm.isEmpty { throw DiskProblem(description: "the disk needs a name") }
        let n = try choose(tabs, s.count, electron: electron, taken: taken)
        if s.count == 1 { return [Side(n, String(nm.prefix(12)), s[0])] }
        return [Side(n, nm.prefix(11) + "0", s[0], second: n + 1), Side(n + 1, nm.prefix(11) + "1", s[1], first: n)]
    }

    /// Onto the card: the disk, read back and compared, and only then its line in the catalogue.
    @MainActor
    static func put(_ m: Mmb, _ sides: [Side], say: (String) -> Void) async throws {
        for s in sides {
            guard free.contains(try await m.read(entryAt(s.n), 16)[15]) else {
                throw DiskProblem(description: "slot \(s.n) on the card is no longer free")
            }
            say("Writing disk \(s.n) (\(s.name)) to the card")
            try await m.write(diskAt(s.n), s.bytes)
            say("Checking disk \(s.n)")
            guard try await m.read(diskAt(s.n), disk) == s.bytes else {
                throw DiskProblem(description: "disk \(s.n) reads back different from the card")
            }
            try await m.write(entryAt(s.n), entry(s.name))
        }
    }

    @MainActor
    static func isThere(_ m: Mmb, _ n: Int) async throws -> Bool { formatted.contains(try await m.read(entryAt(n), 16)[15]) }

    // MARK: - Its records (records.py)

    private static func typed(_ commands: [String]) -> String {
        commands.map { $0.hasPrefix("*") ? "OS.\"\($0.dropFirst())\"" : $0 }.joined(separator: ":")
    }

    private static func insert(_ s: Side) -> [String] {
        if let first = s.first { return ["*DIN 0 \(first)", "*DIN 2 \(s.n)", "*DRIVE 2"] }
        return ["*DIN 0 \(s.n)"] + (s.second.map { ["*DIN 2 \($0)"] } ?? [])
    }

    /// "start", and "start_electron" where that differs.
    static func starts(_ s: Side) -> [(String, JSONValue)] {
        func one(_ lines: [String], _ shift: Bool) -> JSONValue {
            .object([("type", .array([.string(typed(lines))]))] + (shift ? [("shift", .bool(true))] : []))
        }
        let c = s.catalogue
        let ins = insert(s)
        if c.opt == 0 || s.first != nil {
            let boot = c.files.contains { $0.name.uppercased() == "$.!BOOT" }
            return [("start", one(ins + [boot ? "*EXEC !BOOT" : "*CAT"], false))]
        }
        return [("start", one(ins, true)),
                ("start_electron", one(ins + [["*LOAD !BOOT", "*RUN !BOOT", "*EXEC !BOOT"][c.opt - 1]], false))]
    }

    static func num(_ n: Int) -> JSONValue { .number("\(n)") }

    /// What a `disks` record has beside the usual fields.
    static func fields(_ s: Side) -> [(String, JSONValue)] {
        var o: [(String, JSONValue)] = [("name", .string(s.name)), ("opt", num(s.catalogue.opt))]
        if let f = s.first { o.append(("first", num(f))) }
        if let f = s.second { o.append(("second", num(f))) }
        o.append(("insert", .string(typed(insert(s)))))
        o.append(("drive", num(s.first == nil ? 0 : 2)))
        o.append(("files", .array(s.catalogue.files.map {
            .array([.string($0.name), num($0.size), num($0.load), num($0.exec), num($0.basic ? 1 : 0)])
        })))
        return o + starts(s)
    }

    /// The letter file of a disk is its hundreds: 360 -> 3, 1022 -> A.
    static func diskFolder(_ n: Int) -> String { String(Array("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ")[n / 100]) }

    // MARK: - Its instructions: text files, and what its BASIC programs print (instructions.py, for a disk with one title)

    private static let textName = Pattern("INST|README|READ_ME|HELP|DOC|NOTES|RULES|INFO|MANUAL", ignoreCase: true)
    private static let about = [
        #"\b(aim|object|objective) (of|is)\b"#, #"\binstructions\b"#, #"\bkeys?\b|\bjoysticks?\b|\bcursor\b"#,
        #"\byou (must|have to|control|command|play|score|move|can|need|will|should)\b"#,
        #"\byou are (a|an|the|in|on|given|required|to)\b"#, #"\bpoints\b|\bbonus\b"#,
        #"\bto (move|fire|steer|turn|jump|stop|shoot)\b|\b(up|left) .{0,20}\b(down|right)\b"#,
        #"\b(mission|task|quest)\b"#, #"\b(this|the) (game|program)\b"#, #"\bplayers?\b"#,
        #"\bavoid|\bcollect|\bdestroy|\bescape from"#].map { Pattern($0, ignoreCase: true) }
    private static let during = Pattern(
        #"\bI (see|am|can't|don't)\b|\b(nothing happens|you (can't|cannot|see|found|died|fell|have (been|failed|won|lost|run|no))|"#
        + #"not enough|too dark|another g(ame|o)|well done|congratulations|exits|game over|your score|what next|are dead|is (locked|closed|open|here))\b"#,
        ignoreCase: true)
    private static let words = Pattern("[A-Za-z']{2,12}")
    private static let anyWord = Pattern(#"\b[a-z]{2,}\b"#, ignoreCase: true)
    private static let commonWord = Pattern(#"\b(?:the|you|to|your|of|and|is|are)\b"#, ignoreCase: true)
    private static let the = Pattern(#"\bthe\b|\band\b"#)
    private static let notKey = Pattern("[^a-z0-9]")
    private static let white = Pattern("[ \\t\\n\\x0B\\f\\r]+")
    private static let rule = Pattern("[-=_*]{4,}")
    private static let limit = 6000

    private static func key(_ s: String) -> String {
        notKey.replace(the.replace(s.lowercased().replacingOccurrences(of: "&", with: " and "), ""), "")
    }

    private static func basicLines(_ d: ArraySlice<UInt8>) -> [ArraySlice<UInt8>] {
        var out = [ArraySlice<UInt8>]()
        var at = d.startIndex
        while at + 3 < d.endIndex, d[at] == 13, d[at + 1] < 0x80, d[at + 3] >= 4 {
            let end = min(d.endIndex, at + Int(d[at + 3]))
            out.append(d[min(at + 4, end)..<end])
            at += Int(d[at + 3])
        }
        return out
    }

    private static func wordy(_ s: String) -> Bool {
        let n = words.matches(s).reduce(0) { $0 + $1.count }
        return n > 0 && Double(s.filter { $0.isLetter || $0 == " " }.count) > 0.75 * Double(s.count)
            && Double(n) > 0.6 * Double(s.filter { $0 != " " }.count)
    }

    private static func explains(_ run: [String]) -> Bool {
        let t = run.joined(separator: " ")
        return run.count >= 3 && Double(t.count) / Double(run.count) >= 18 && about.filter { $0.isIn(t) }.count >= 3
            && Double(during.count(t)) <= Double(t.count) / 400
    }

    /// Screen lines to paragraphs: a line goes on in the next unless it ends a sentence or is short.
    private static func join(_ lines: [String]) -> String {
        var t = ""
        var lastLine = 0
        for s in lines {
            if let l = t.last {
                if ".!?:".contains(l) || lastLine < 24 { t += "\n"; lastLine = 0 } else { t += " "; lastLine += 1 }
            }
            t += s
            lastLine += s.count
        }
        return t
    }

    /// What is between the quotes of a line that prints or holds data.
    private static func quoted(_ line: ArraySlice<UInt8>) -> [String] {
        if line.first == 0xF4 { return [] }                                             // REM
        let l = Array(line)
        guard l.contains(0xF1) || l.contains(0xDC) || zip(l, l.dropFirst()).contains(where: { $0 == 0x28 && $1 == 0x22 }) else { return [] }
        var out = [String]()
        var i = 0
        while let a = l[i...].firstIndex(of: 0x22), let b = l[(a + 1)...].firstIndex(of: 0x22) {
            let s = spaces.replace(text(l[(a + 1)..<b].map { (32...126).contains($0) ? $0 : 32 }), " ").trimmingCharacters(in: .whitespaces)
            if s.count >= 3, wordy(s) { out.append(s) }
            i = b + 1
        }
        return out
    }

    private static func printed(_ d: ArraySlice<UInt8>) -> String {
        var runs: [[String]] = [[]]
        var quiet = 0
        for line in basicLines(d) {
            let found = quoted(line)
            quiet = found.isEmpty ? quiet + 1 : 0
            if quiet > 4, !runs[runs.count - 1].isEmpty { runs.append([]) }
            let before = Set(runs[runs.count - 1])
            runs[runs.count - 1] += found.filter { !before.contains($0) }
        }
        return runs.filter(explains).map(join).joined(separator: "\n\n")
    }

    /// A text file, without printer commands and underlining; nil when it isn't text.
    private static func plain(_ d: ArraySlice<UInt8>) -> String? {
        let good = d.filter { (32...126).contains($0) || $0 == 9 || $0 == 10 || $0 == 13 }.count
        if d.isEmpty || Double(good) < 0.97 * Double(d.count) { return nil }
        var lines: [[UInt8]] = [[]]
        var i = d.startIndex
        while i < d.endIndex {
            let c = d[i]
            if c == 13 || c == 10 {                     // CR LF, LF CR or one of them
                lines.append([])
                if i + 1 < d.endIndex, d[i + 1] == (c == 13 ? 10 : 13) { i += 1 }
            } else { lines[lines.count - 1].append(c) }
            i += 1
        }
        var out = [String](), para = [String]()
        for x in lines + [[]] {
            let s = rule.replace(white.replace(text(x), " ").trimmingCharacters(in: .whitespacesAndNewlines), "")
                .trimmingCharacters(in: .whitespacesAndNewlines)
            if !s.isEmpty { para.append(s) } else if !para.isEmpty { out.append(join(para)); para = [] }
        }
        return out.joined(separator: "\n\n")
    }

    private static func sentences(_ t: String) -> Bool { anyWord.count(t) >= 25 && commonWord.count(t) >= 4 }

    static func instructions(_ sides: [Side], _ title: String) -> String {
        var texts = [String]()
        let own = key(title)
        for s in sides {
            var seen = Set<String>()
            let files = Array(s.catalogue.files.reversed().filter { seen.insert($0.name).inserted }.reversed())
            for f in files where f.size <= 40000 {
                let named = textName.isIn(f.name)
                if !named && !f.basic { continue }
                let d = s.bytes[min(f.at, s.bytes.count)..<min(f.at + f.size, s.bytes.count)]
                guard let t = f.basic ? printed(d) : plain(d), !t.isEmpty, sentences(t), !texts.contains(t) else { continue }
                if named || own.count >= 5 && key(String(t.prefix(200))).contains(own) { texts.append(t) }
            }
        }
        return String(texts.joined(separator: "\n\n").prefix(limit))
    }
}

/// The card's title list, as far as adding a disk needs it.
@MainActor
protocol DiskTitles {
    func sync() async
    /// Every number with a `disks` record, those being added too.
    func taken() -> Set<Int>
    func disk(_ n: Int) -> JSONValue?
    /// New ("entry" not in the list) or over the one read last; `TitleListWriter.Changed` when another was first.
    func put(_ rec: JSONValue) async throws
    func remove(_ section: String, _ n: Int) async throws
    func newEntry(_ section: String) async throws -> Int
}

/// Adding a disk: the order of adddisk.py. A record marked "adding" takes the slot (another launcher then gets the next one),
/// the disk goes in and is compared, then the finished records. Cut off, `finish` goes on from what is there.
@MainActor
struct AcornDiskAdder {
    let list: DiskTitles
    let mmb: Mmb
    let say: (String) -> Void

    /// Returns the new title's id.
    func add(_ file: String, _ data: [UInt8], electron: Bool, name: String?, today: String) async throws -> String {
        let machine = electron ? "electron" : "beeb"
        let mark = JSONValue.object([("file", .string(file)), ("day", .string(today))])
        await list.sync()
        var sides = [AcornDisk.Side]()
        for attempt in 1...4 {
            sides = try AcornDisk.plan(file, data, electron: electron, name: name, tabs: try await AcornDisk.tables(mmb), taken: list.taken())
            var given = [Int]()
            do {
                for s in sides {
                    var o: [(String, JSONValue)] = [
                        ("title", .string(s.name)), ("entry", AcornDisk.num(s.n)), ("section", .string("disks")),
                        ("folder", .string(AcornDisk.diskFolder(s.n))), ("profile", .string(machine)), ("name", .string(s.name)),
                        ("added", mark), ("adding", .bool(true))]
                    if let f = s.first { o.append(("first", AcornDisk.num(f))) }
                    if let f = s.second { o.append(("second", AcornDisk.num(f))) }
                    try await list.put(.object(o))
                    given.append(s.n)
                }
                break
            } catch is TitleListWriter.Changed {
                await list.sync()
                for n in given { try await list.remove("disks", n) }
                if attempt == 4 { throw DiskProblem(description: "another launcher keeps taking the free slots") }
            }
        }
        try await AcornDisk.put(mmb, sides, say: say)
        return try await records(sides, machine, mark)
    }

    private func records(_ sides: [AcornDisk.Side], _ machine: String, _ mark: JSONValue) async throws -> String {
        say("Putting it in the title list")
        let d = sides[0]
        let title = sides.count == 2 ? String(d.name.dropLast()) : d.name
        let text = AcornDisk.instructions(sides, title)
        let n = try await list.newEntry(machine)
        var o: [(String, JSONValue)] = [
            ("title", .string(title)), ("entry", AcornDisk.num(n)), ("section", .string(machine)),
            ("folder", .string(TitleListWriter.folderOf(title))), ("profile", .string(machine)), ("disk", AcornDisk.num(d.n))]
        o += AcornDisk.starts(d)
        if !text.isEmpty { o.append(("instructions", .string(text))) }
        o.append(("added", mark))
        try await list.put(.object(o))
        for s in sides {
            guard var rec = list.disk(s.n) else { throw DiskProblem(description: "disk \(s.n) left the list") }
            for k in ["adding", "first", "second"] { rec = rec.setting(k, nil) }
            for (k, v) in AcornDisk.fields(s) { rec = rec.setting(k, v) }
            try await list.put(rec)
        }
        return "\(machine)/\(n)"
    }

    /// A disk that was cut off: into the list if it is whole on the card, else its slot is given back (nil).
    func finish(_ numbers: [Int]) async throws -> String? {
        await list.sync()
        let recs = try numbers.map { n -> JSONValue in
            guard let r = list.disk(n) else { throw DiskProblem(description: "another launcher has dealt with it already") }
            return r
        }
        let second = recs[0]["second"]?.int
        var whole = second == nil || numbers.contains(second!)
        for n in numbers where whole { whole = try await AcornDisk.isThere(mmb, n) }
        if whole {
            var sides = [AcornDisk.Side]()
            for (n, r) in zip(numbers, recs) {
                sides.append(.init(n, r["name"]?.string ?? "", try await mmb.read(AcornDisk.diskAt(n), AcornDisk.disk),
                                   first: r["first"]?.int, second: r["second"]?.int))
            }
            return try await records(sides, recs[0]["profile"]?.string ?? "beeb", recs[0]["added"] ?? .bool(true))
        }
        for n in numbers { try await list.remove("disks", n) }
        return nil
    }

    /// The disks whose adding was cut off, both sides together.
    static func unfinished(_ adding: [Int: JSONValue]) -> [[Int]] {
        adding.sorted { $0.key < $1.key }
            .filter { _, r in r["first"]?.int.map { adding[$0] == nil } ?? true }
            .map { n, r in [n] + (r["second"]?.int.flatMap { adding[$0] != nil ? [$0] : nil } ?? []) }
    }
}
