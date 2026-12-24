import Foundation
import Observation

/// The board for a `TitleListWriter`, when the job that has the board has looked already whether the card may be written.
@MainActor
final class BoardShell: ShellRunner {
    private let board: Board
    init(_ board: Board) { self.board = board }
    func run(_ commands: [String], stopWhen: ((CommandReply) -> Bool)?) async -> BatchResult {
        await board.run(commands, stopWhen: stopWhen)
    }
}

/// This phone's changes to Acorn titles, shown at once and kept on the phone until the card has them (the web launcher's
/// launcher/acorn/cardlist.py and Android's library/AcornChanges.kt, the same rules). Usually that is a second or two. They
/// wait while the board is off, or while the Atom runs, which a write restarts: then until the next Play, another machine or
/// "Save now". If another launcher changed the same thing meanwhile, theirs stays and the user is told.
@MainActor
@Observable
final class AcornChanges {
    /// `field`: one of the record's, or "fav". `base`: what the card had when it was first changed here.
    struct Change: Equatable {
        var id: String
        var field: String
        var value: JSONValue?
        var base: JSONValue?
    }
    struct Problem: Error, CustomStringConvertible { var description: String }

    private(set) var pending: [Change] = []
    /// Why they wait: "atom", "acorn" (saving would restart it), or what went wrong; empty while being saved.
    private(set) var why = ""
    /// Something the user should hear (a change that lost against another launcher's).
    var told: String?
    /// The card's favourites, as last read.
    private(set) var cardFavourites: Set<String> = []

    /// They wait for the user, not for a connection.
    var held: Bool { why == "atom" || why == "acorn" }

    @ObservationIgnored private let file: URL
    @ObservationIgnored private let library: Library
    @ObservationIgnored private let sync: LibrarySync
    @ObservationIgnored private let board: Board
    @ObservationIgnored private let host: () -> String?
    @ObservationIgnored private var saving = false

    nonisolated static let on = JSONValue.bool(true)
    private static let favsFile = "favorites.txt"

    init(file: URL, library: Library, sync: LibrarySync, board: Board, host: @escaping () -> String?) {
        self.file = file
        self.library = library
        self.sync = sync
        self.board = board
        self.host = host
        pending = Self.load(file)
        let favs = (try? String(contentsOf: sync.url(Self.favsFile), encoding: .utf8)) ?? ""
        cardFavourites = Set(favs.split(whereSeparator: \.isNewline).map(String.init))
    }

    // MARK: - The rules

    /// nil, null, "", {} and false are all "nothing".
    nonisolated static func norm(_ v: JSONValue?) -> JSONValue? {
        switch v {
        case nil, .null?, .bool(false)?: return nil
        case .string(let s)? where s.isEmpty: return nil
        case .object(let o)? where o.isEmpty: return nil
        default: return v
        }
    }

    /// The same value, whatever order an object's fields are in (another launcher may write them in its own).
    nonisolated static func same(_ a: JSONValue?, _ b: JSONValue?) -> Bool {
        func sorted(_ v: JSONValue) -> JSONValue {
            switch v {
            case .object(let o): return .object(o.map { ($0.0, sorted($0.1)) }.sorted { $0.0 < $1.0 })
            case .array(let a): return .array(a.map(sorted))
            default: return v
            }
        }
        return norm(a).map(sorted) == norm(b).map(sorted)
    }

    nonisolated static func withField(_ rec: JSONValue, _ field: String, _ value: JSONValue?) -> JSONValue {
        rec.setting(field, norm(value))
    }

    /// Changes this launcher may put over what the card has now: untouched since, or the same already.
    nonisolated static func mayPut(_ c: Change, _ onCard: JSONValue?) -> Bool { same(onCard, c.base) || same(onCard, c.value) }

    /// `old` with one more change; one that goes back to what the card has falls out.
    nonisolated static func add(_ old: [Change], id: String, field: String, value: JSONValue?, onCard: JSONValue?) -> [Change] {
        let was = old.first { $0.id == id && $0.field == field }
        let base = was != nil ? was!.base : onCard
        let rest = old.filter { !($0.id == id && $0.field == field) }
        return same(value, base) ? rest : rest + [Change(id: id, field: field, value: norm(value), base: norm(base))]
    }

    // MARK: - What the pages show

    func view(_ t: CatalogTitle) -> CatalogTitle {
        let id = AcornTitles.id(t)
        let mine = pending.filter { $0.id == id && $0.field != "fav" }
        guard !mine.isEmpty, let rec = t.record else { return t }
        var v = t
        v.recordText = mine.reduce(rec) { Self.withField($0, $1.field, $1.value) }.compact
        v.acorn = AcornTitles.info(v.recordText)
        return v
    }

    var favourites: Set<String> {
        pending.filter { $0.field == "fav" }.reduce(into: cardFavourites) { f, c in
            if c.value != nil { f.insert(c.id) } else { f.remove(c.id) }
        }
    }

    // MARK: - Changing

    func change(_ t: CatalogTitle, _ field: String, _ value: JSONValue?) {
        let id = AcornTitles.id(t)
        let now = field == "fav" ? (cardFavourites.contains(id) ? Self.on : nil) : library.current(t)?.record?[field]
        pending = Self.add(pending, id: id, field: field, value: value, onCard: now)
        store()
        saveSoon()
    }

    func change(_ t: CatalogTitle, _ field: String, text: String?) { change(t, field, text.map { .string($0) }) }

    /// Tries what waits, unless a Play or another save is going on.
    func saveSoon() {
        Task { @MainActor in
            guard !pending.isEmpty, board.job.tryLock() else { return }
            defer { board.job.unlock() }
            _ = await flush(force: false)
        }
    }

    /// Saves what waits; call it holding the board's job. `force`: even if that restarts the Atom. True: nothing waits.
    @discardableResult
    func flush(force: Bool) async -> Bool {
        if saving { return false }
        saving = true
        defer { saving = false }
        if pending.isEmpty { return true }
        why = ""
        let now = await board.refresh()
        if let block = Cores.writeBlock(now), !(force && now.running != nil) { why = block; return false }
        do {
            guard let h = host() else { throw Problem(description: "the board has no WiFi address yet") }
            await sync.sync(host: h, quiet: true)
            await library.reloadIfChanged()
            try await readFavourites()
            var ids = [String]()
            for c in pending where !ids.contains(c.id) { ids.append(c.id) }
            for id in ids { try await save(id, host: h) }
        } catch {
            why = "\(error)"
        }
        await library.reloadIfChanged()
        store()
        return pending.isEmpty
    }

    /// The card's favourites, over whatever link there is (reading them restarts nothing).
    func readFavourites() async throws {
        guard let lines = await board.run(["fav acorn"]).replies.first?.lines else { return }
        guard lines.contains(where: { $0.hasPrefix("OK") }) else {
            throw Problem(description: "the Pico needs an update for the Acorn list")
        }
        keepFavourites(Set(lines.filter { $0.hasPrefix("fav ") }.map { $0.dropFirst(4).trimmingCharacters(in: .whitespaces) }))
    }

    private func keepFavourites(_ f: Set<String>) {
        if f == cardFavourites { return }
        cardFavourites = f
        try? FileManager.default.createDirectory(at: sync.root, withIntermediateDirectories: true)
        try? Data(f.sorted().map { $0 + "\n" }.joined().utf8).write(to: sync.url(Self.favsFile), options: .atomic)
    }

    private func save(_ id: String, host: String) async throws {
        let mine = pending.filter { $0.id == id }
        if let c = mine.first(where: { $0.field == "fav" }) {
            let r = await board.run(["fav acorn \(c.value != nil ? "add" : "remove") \(id)"])
            guard let lines = r.replies.first?.lines else {
                throw Problem(description: r.failure?.description ?? "no answer from the board")
            }
            guard lines.contains(where: { $0.hasPrefix("OK") }) else {
                throw Problem(description: String(lines.joined(separator: " ").prefix(200)))
            }
            keepFavourites(c.value != nil ? cardFavourites.union([id]) : cardFavourites.subtracting([id]))
        }
        let fields = mine.filter { $0.field != "fav" }
        let parts = id.split(separator: "/").map(String.init)
        if !fields.isEmpty, parts.count == 2, let entry = Int(parts[1]) {
            for attempt in 1...3 {
                let t = parts[0] == "disks" ? library.acornDisks[entry] : library.titles(parts[0]).first { $0.entry == entry }
                guard let t, let rec = t.record else { told = "A title you changed was removed on another launcher"; break }
                let use = fields.filter { Self.mayPut($0, rec[$0.field]) }
                let lost = fields.filter { !Self.mayPut($0, rec[$0.field]) }
                if !lost.isEmpty {
                    told = "\(t.title): \(lost.map(\.field).joined(separator: ", ")) was changed on another launcher too. "
                        + "Theirs is shown now; yours was not saved."
                }
                if use.isEmpty { break }
                do {
                    try await TitleListWriter(shell: BoardShell(board), host: host, sync: sync, lib: "lib acorn")
                        .put(t, use.reduce(rec) { Self.withField($0, $1.field, $1.value) })
                    break
                } catch is TitleListWriter.Changed {
                    if attempt == 3 { throw Problem(description: "this title keeps changing on another launcher") }
                    await sync.sync(host: host, quiet: true)
                    await library.reloadIfChanged()
                }
            }
        }
        // done, except what was changed here again meanwhile
        pending = pending.compactMap { c in
            guard let m = mine.first(where: { $0.id == c.id && $0.field == c.field }) else { return c }
            if Self.same(m.value, c.value) { return nil }
            var again = c
            again.base = m.value
            return again
        }
        store()
    }

    // MARK: - Kept on the phone

    private static func load(_ file: URL) -> [Change] {
        guard let text = try? String(contentsOf: file, encoding: .utf8), let list = (try? JSONValue.parse(text))?.array else { return [] }
        return list.compactMap { o in
            guard let id = o["id"]?.string, let field = o["field"]?.string else { return nil }
            return Change(id: id, field: field, value: norm(o["value"]), base: norm(o["base"]))
        }
    }

    private func store() {
        let list = JSONValue.array(pending.map { c in
            .object([("id", .string(c.id)), ("field", .string(c.field)), ("value", c.value ?? .null), ("base", c.base ?? .null)])
        })
        try? FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? Data(list.compact.utf8).write(to: file, options: .atomic)
    }
}
