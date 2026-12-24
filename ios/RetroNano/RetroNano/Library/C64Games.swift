import CryptoKit
import Foundation

/// One game: the files in the card's C64 folder with one name, its quickest form first (docs/card-format-c64.md).
struct C64Game: Hashable {
    var title: String
    var files: [String]
    var picture: String?
    var original: String?
    var key: String { C64Games.key(title) }
}

struct C64Problem: Error, CustomStringConvertible { var description: String }

/// The web launcher's launcher/c64 (server.py, addgame.py, gamepics.py) and Android's library/C64Games.kt: the rules, without
/// the network.
enum C64Games {
    static let folder = "C64"
    static let pictures = "Launcher/c64/pictures"
    /// The first picture of each game that was changed since.
    static let originals = "Launcher/c64/originals"
    static let removed = "Launcher/c64/removed"
    static let part = "adding.tmp"                      // not a game's ending, so no list shows it
    static let mostIn = 64 << 20                        // a download
    private static let mostFile = 2 << 20
    private static let mostFound = 40
    static let kinds = ["crt": "Cartridge", "d64": "Disk", "g64": "Disk", "prg": "Program"]
    private static let order = ["crt", "d64", "g64", "prg"]
    private static let cartridges: Set<Int> = [0, 1, 3, 4, 5, 7, 8, 9, 10, 13, 15, 17, 18, 19, 20, 21, 22, 28, 32, 33, 36, 43, 54, 57, 60, 83, 85, 99]
    private static let d64: Set<Int> = [174848, 175531, 196608, 197376]
    private static let nameRule = Pattern(#"[A-Za-z0-9!&'(),+_-]([A-Za-z0-9 !&'(),.+_-]{0,58}[A-Za-z0-9!&'()+_-])?"#)
    private static let devices = Pattern(#"(con|prn|aux|nul|com\d|lpt\d)(\..*)?"#, ignoreCase: true)
    private static let cardName = Pattern(#"(.+)\.([0-9a-f]{8})\.webp"#)
    private static let white = Pattern(#"\s+"#)

    private static func split(_ name: String) -> (base: String, end: String) {
        guard let dot = name.lastIndex(of: ".") else { return (name, "") }
        return (String(name[..<dot]), String(name[name.index(after: dot)...]))
    }
    static func ext(_ name: String) -> String {
        let e = split(name).end.lowercased()
        return kinds[e] == nil ? "" : e
    }
    static func kind(_ file: String) -> String { kinds[ext(file)] ?? "?" }
    static func base(_ file: String) -> String { split(file).base }

    static func games(_ names: [String], _ pictures: [String], _ originals: [String] = []) -> [C64Game] {
        let pics = onCard(pictures), firsts = onCard(originals)
        let good = names.filter { !ext($0).isEmpty && !base($0).isEmpty }
        return Dictionary(grouping: good) { base($0).lowercased() }.values.map { files in
            let f = files.sorted { (order.firstIndex(of: ext($0))!, $0) < (order.firstIndex(of: ext($1))!, $1) }
            let title = base(f[0])
            return C64Game(title: title, files: f, picture: pics[key(title)], original: firsts[key(title)])
        }.sorted { $0.title.lowercased() < $1.title.lowercased() }
    }

    // MARK: - Pictures

    static func key(_ title: String) -> String {
        let plain = Set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 !&'(),+-_.~".utf8)
        return title.lowercased().utf8.map { plain.contains($0) ? String(UnicodeScalar($0)) : String(format: "%%%02X", $0) }.joined()
    }
    static func pictureName(_ title: String, _ data: Data) -> String {
        "\(key(title)).\(Insecure.SHA1.hash(data: data).prefix(4).map { String(format: "%02x", $0) }.joined()).webp"
    }
    /// A game's key -> its picture's file name; of two (two launchers at once) every launcher takes the last.
    static func onCard(_ names: [String]) -> [String: String] {
        names.sorted().reduce(into: [:]) { m, n in if let g = cardName.whole(n) { m[g[1]] = n } }
    }

    // MARK: - A downloaded file

    struct Found { var from: String; var title: String; var ext: String; var data: Data; var problem: String }

    static func wrong(_ ext: String, _ data: Data) -> String {
        let d = [UInt8](data)
        func has(_ s: String, at: Int) -> Bool { d.count >= at + s.utf8.count && Array(d[at..<at + s.utf8.count]) == Array(s.utf8) }
        switch ext {
        case "crt":
            let end = min(d.count, 0x110)
            guard d.count >= 0x50, has("C64 CARTRIDGE   ", at: 0), (0x20..<end).contains(where: { $0 + 4 <= end && has("CHIP", at: $0) }) else {
                return "not a C64 cartridge file"
            }
            let kind = Int(d[0x16]) << 8 | Int(d[0x17])
            return cartridges.contains(kind) ? "" : "a cartridge of type \(kind), which this C64 can't run"
        case "d64": return d64.contains(d.count) ? "" : "not a whole 1541 disk (\(d.count) bytes)"
        case "g64": return has("GCR-1541", at: 0) ? "" : "not a G64 disk"
        default: return (3...65538).contains(d.count) ? "" : "too short or too long for a program"
        }
    }

    private static let notTitle = Pattern("[^A-Za-z0-9!&'(),.+-]+")
    private static let versionEnd = Pattern(#"[ -]v?\d+(\.\d+)+$"#, ignoreCase: true)

    /// A game's name out of a file's: ouch_run_v1.2 -> Ouch Run
    static func title(_ name: String) -> String {
        func ends(_ s: String) -> String { s.trimmingCharacters(in: CharacterSet(charactersIn: " .,")) }
        var t = notTitle.replace(name, " ").trimmingCharacters(in: .whitespaces)
        t = ends(String(ends(versionEnd.replace(t, "")).prefix(50)))
        if t == t.lowercased() {                        // each word with a capital
            var inWord = false
            t = String(t.map { c in
                let small = c >= "a" && c <= "z"
                defer { inWord = small }
                return small && !inWord ? Character(c.uppercased()) : c
            })
        }
        return t.isEmpty ? "Game" : t
    }

    static func look(_ file: String, _ data: Data) throws -> [Found] {
        func last(_ p: String) -> String { p.split(whereSeparator: { $0 == "/" || $0 == "\\" }).last.map(String.init) ?? p }
        let name = last(file)
        var files = [(String, Data)]()
        if name.lowercased().hasSuffix(".zip") {
            var many = 0
            do {
                files = try Archive.unzip(data, most: mostFile) { n in
                    guard !ext(n).isEmpty, !n.contains("__MACOSX") else { return false }
                    many += 1
                    return many <= mostFound
                }.map { (last($0.0), $0.1) }
            } catch { throw C64Problem(description: "this zip can't be read: \(error)") }
            if many > mostFound { throw C64Problem(description: "more than \(mostFound) games in one zip: unpack it and add the ones you want") }
        } else if !ext(name).isEmpty { files = [(name, data)] }
        if files.isEmpty { throw C64Problem(description: "no .crt, .d64, .g64 or .prg file in it") }
        return files.map { n, d in
            Found(from: n, title: title(base(n)), ext: ext(n), data: d, problem: d.count > mostFile ? "too large for a C64 game" : wrong(ext(n), d))
        }
    }

    /// A name as it is kept: single spaces, none at the ends.
    static func tidy(_ title: String) -> String { white.replace(title.trimmingCharacters(in: .whitespacesAndNewlines), " ") }

    /// The new files' names; a `C64Problem` when one can't be a name or is `there` already.
    static func names(_ wanted: [(Found, String)], there: [String]) throws -> [String] {
        let out = try wanted.map { f, t -> String in
            let title = tidy(t)
            guard nameRule.whole(title) != nil, devices.whole(title) == nil else {
                throw C64Problem(description: "\"\(title)\" can't be a name here: use letters, numbers, spaces and - ' ! & ( ), up to 60")
            }
            if !f.problem.isEmpty { throw C64Problem(description: "\(f.from): \(f.problem)") }
            return "\(title).\(f.ext)"
        }
        if out.isEmpty || Set(out.map { $0.lowercased() }).count != out.count {
            throw C64Problem(description: "choose at least one, and give each file of the same kind its own name")
        }
        let have = Set(there.map { $0.lowercased() })
        if let n = out.first(where: { have.contains($0.lowercased()) }) { throw C64Problem(description: "\(n) is on the card already: choose another name") }
        return out
    }

    // MARK: - Playing

    /// Loads the disk's first program and starts it: R, shift-U and Enter wait in the C64's own keyboard buffer (keys.py).
    private static let run = "POKE631,82:POKE632,213:POKE633,13:POKE198,3:LOAD\"*\",8,1"
    static let bootMs = 4000

    static func typing(_ line: String = run) -> [String] {
        let other: [Character: Int] = [" ": 0x2C, "\n": 0x28, ",": 0x36, ":": 0x33, "*": 0x30, "0": 0x27, "\"": 0x1F]
        var out = [String]()
        for c in line + "\n" {
            let a = Int(c.asciiValue!)
            let usage = c >= "A" && c <= "Z" ? 0x04 + a - 65 : c >= "1" && c <= "9" ? 0x1E + a - 49 : other[c]!
            let key = "key " + String(format: "%02x", usage)
            if c == "\"" { out += ["key e1 down", "pause 30"] }
            out += ["\(key) down", "pause 60", "\(key) up"]
            if c == "\"" { out.append("key e1 up") }
            out.append("pause 40")
        }
        return out + ["key release"]
    }

    /// From a running C64 to the game: a cartridge or a game that runs would keep the C64 to itself, so out with it first.
    static func playCommands(_ file: String) -> [String] {
        switch ext(file) {
        case "crt": return ["mount 1 \(folder)/\(file)"]
        case "prg": return ["eject 1", "pause \(bootMs)", "mount 2 \(folder)/\(file)"]
        default: return ["mount 0 \(folder)/\(file)", "eject 1", "pause \(bootMs)"] + typing()
        }
    }
}

/// The card's files, as far as the C64 needs them.
@MainActor
protocol CardFiles: AnyObject {
    /// The files' names; empty when the folder isn't there.
    func list(_ folder: String) async throws -> [String]
    func get(_ path: String) async throws -> Data
    func put(_ path: String, _ data: Data) async throws
    /// False: the card didn't take it (the new name exists, or the file is in a drive).
    func rename(_ from: String, _ to: String) async throws -> Bool
    @discardableResult func delete(_ path: String) async throws -> Bool
    func mkdirs(_ path: String) async throws
}

final class FTPCard: CardFiles {
    private let f: FTPClient
    init(_ f: FTPClient) { self.f = f }
    private static let line = Pattern(#"([d-])\S*\s+\d+\s+\S+\s+\S+\s+(\d+)\s+\S+\s+\d+\s+\S+ (.+)"#)
    static func files(_ lines: [String]) -> [String] { lines.compactMap { line.whole($0) }.filter { $0[1] == "-" }.map { $0[3] } }

    func list(_ folder: String) async throws -> [String] {
        do { try await f.cwd("/\(folder)") } catch FTPError.reply(550, _) { return [] }
        return Self.files(try await f.list())
    }
    func get(_ path: String) async throws -> Data { try await f.retrieveData("/\(path)") }
    func put(_ path: String, _ data: Data) async throws { try await f.store("/\(path)", data) }
    func rename(_ from: String, _ to: String) async throws -> Bool { try await f.rename("/\(from)", "/\(to)") }
    func delete(_ path: String) async throws -> Bool { try await f.delete("/\(path)") }
    func mkdirs(_ path: String) async throws { try await f.mkdirs("/\(path)") }
}

/// Changing the card: a new file goes there under a name no list shows, is read back, and only then gets its own.
@MainActor
struct C64Editor {
    let card: CardFiles
    let say: (String) -> Void

    private func place(_ folder: String, _ name: String, _ data: Data) async throws {
        let part = "\(folder)/\(C64Games.part)"
        for go in 1...2 {
            try await card.put(part, data)
            if try await card.get(part) == data { break }
            if go == 2 { throw C64Problem(description: "\(name) doesn't read back right from the card: not added") }
        }
        guard try await card.rename(part, "\(folder)/\(name)") else {
            throw C64Problem(description: "the card didn't take the name \(name): is there one already?")
        }
    }

    func add(_ wanted: [(C64Games.Found, String)]) async throws {
        let names = try C64Games.names(wanted, there: try await card.list(C64Games.folder))
        try await card.mkdirs(C64Games.folder)
        for (w, n) in zip(wanted, names) {
            say("Copying \(n) (\(w.0.data.count / 1024) KB)")
            try await place(C64Games.folder, n, w.0.data)
        }
    }

    /// `files` must be out of the drives. They are moved on the card, not deleted.
    func remove(_ files: [String]) async throws {
        try await card.mkdirs(C64Games.removed)
        var there = Set(try await card.list(C64Games.removed).map { $0.lowercased() })
        for n in files {
            var to = n
            var i = 2
            while there.contains(to.lowercased()) {
                to = "\(C64Games.base(n)) (\(i)).\(n.dropFirst(C64Games.base(n).count + 1))"
                i += 1
            }
            say("Removing \(n)")
            guard try await card.rename("\(C64Games.folder)/\(n)", "\(C64Games.removed)/\(to)") else {
                throw C64Problem(description: "the card didn't let \(n) go")
            }
            there.insert(to.lowercased())
        }
    }

    /// `data`: the picture as it is kept; nil takes it away. Returns its name. The new one is there before the old one goes.
    @discardableResult
    func picture(_ title: String, _ data: Data?) async throws -> String? {
        let name = data.map { C64Games.pictureName(title, $0) }
        let there = try await card.list(C64Games.pictures)
        if let name, let data, !there.contains(name) {
            say("Sending the picture to the card")
            try await card.mkdirs(C64Games.pictures)
            try await place(C64Games.pictures, name, data)
        }
        try await clear(title, there, but: name, keepFirst: true)
        return name
    }

    /// Back to the first picture, which the card kept.
    func original(_ title: String) async throws {
        let there = try await card.list(C64Games.pictures)
        guard let first = C64Games.onCard(try await card.list(C64Games.originals))[C64Games.key(title)] else {
            throw C64Problem(description: "this game's original picture isn't on the card")
        }
        say("Putting the original picture back")
        if there.contains(first) {
            try await card.delete("\(C64Games.originals)/\(first)")         // it is the present one already
        } else if !(try await card.rename("\(C64Games.originals)/\(first)", "\(C64Games.pictures)/\(first)")) {
            throw C64Problem(description: "the card didn't move the original picture")
        }
        try await clear(title, there, but: first, keepFirst: false)
    }

    /// The game's other pictures go; the first one it ever had stays among the originals.
    private func clear(_ title: String, _ there: [String], but: String?, keepFirst: Bool) async throws {
        let mine = C64Games.key(title)
        func ofKey(_ names: [String]) -> [String] { names.filter { C64Games.onCard([$0])[mine] != nil } }
        var old = ofKey(there).filter { $0 != but }.sorted()
        if keepFirst, let last = old.last, ofKey(try await card.list(C64Games.originals)).isEmpty {
            try await card.mkdirs(C64Games.originals)
            if try await card.rename("\(C64Games.pictures)/\(last)", "\(C64Games.originals)/\(last)") { old.removeLast() }
        }
        for n in old { try await card.delete("\(C64Games.pictures)/\(n)") }
    }
}
