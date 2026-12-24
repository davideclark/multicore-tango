import CoreGraphics
import Foundation

/// Changes to the Acorn list that need files on the card: a title's picture, and adding a disk (Android's
/// library/AcornEditor.kt). Call them holding the board's job, when the card may be written.
@MainActor
final class AcornEditor {
    struct Problem: Error, CustomStringConvertible { var description: String }
    enum Picture { case new(CGImage), none, original }

    private let host: String
    private let library: Library
    private let sync: LibrarySync
    private let writer: TitleListWriter
    /// (the writer only borrows its shell)
    private let shell: BoardShell

    init(board: Board, host: String, library: Library, sync: LibrarySync) {
        self.host = host
        self.library = library
        self.sync = sync
        shell = BoardShell(board)
        writer = TitleListWriter(shell: shell, host: host, sync: sync, lib: "lib acorn")
    }

    private func fresh() async { await sync.sync(host: host, quiet: true); await library.reloadIfChanged() }

    private func ftp<T>(_ work: (FTPClient) async throws -> T) async throws -> T {
        let f = FTPClient(host: host)
        defer { f.close() }
        try await f.connect()
        return try await work(f)
    }

    // MARK: - Pictures

    nonisolated private static let screen = ["shot-s.jpg", "shot-l.jpg", "icon-s.565", "icon-l.565"]

    nonisolated static func hasOriginal(_ rec: JSONValue) -> Bool { rec["media"]?["first"]?.bool == true }

    /// The record's new "media" (docs/card-format-acorn.md, "Pictures"). `shot`: the full picture's file name, nil = no
    /// picture; `first`: an original stays beside it.
    nonisolated static func media(_ dir: String, _ shot: String?, first: Bool, stamp: String) -> JSONValue {
        func names(_ l: [String]) -> JSONValue { .array(l.map { .string($0) }) }
        var o: [(String, JSONValue)]
        if let shot {
            o = [("shot", .string("\(dir)/\(shot)")), ("phone_files", names(["shot-phone.jpg"])), ("screen", names(screen))]
        } else { o = [("none", .bool(true))] }
        if first { o.append(("first", .bool(true))) }
        o.append(("stamp", .string(stamp)))
        return .object(o)
    }

    /// The original stays on the card when a picture first replaces it, so that any launcher can go back to it.
    func setPicture(_ title: CatalogTitle, _ what: Picture, say: (String) -> Void) async throws {
        await fresh()
        guard let t = library.current(title), let entry = t.entry else { throw Problem(description: "this title is no longer in the list") }
        guard let rec = t.record else { throw Problem(description: "this title has no record") }
        let dir = TitleList.mediaDir(t.section, entry)
        let base = "/\(sync.folder)"
        let oldShot = rec["media"]?["shot"]?.string.flatMap { $0.isEmpty ? nil : $0 }
        let first = Self.hasOriginal(rec)
        func sizes(_ b: CGImage) -> [(String, Data)] {
            Pictures.files(section: t.section, cover: nil, shot: b).filter { !$0.0.hasPrefix("cover") }
        }
        var files = [(String, Data)]()
        var shot: String?
        var keep = first || oldShot != nil
        var isOriginal = false
        switch what {
        case .original:
            guard first else { throw Problem(description: "the original picture isn't on the card") }
            say("Fetching the original picture")
            let data = try await ftp { try await $0.retrieveData("\(base)/\(dir)/first.webp") }
            files = sizes(try Pictures.load(data)).filter { $0.0 != "shot.jpg" } + [("shot.webp", data)]
            shot = "shot.webp"
            keep = false
            isOriginal = true
        case .new(let b):
            files = sizes(b)
            shot = "shot.jpg"
        case .none: break
        }
        if !isOriginal, !first, let oldShot {
            say("Keeping the original picture on the card")
            files.append(("first.webp", try await ftp { try await $0.retrieveData("\(base)/\(oldShot)") }))
        }
        if !files.isEmpty {
            try await ftp { f in
                try await f.mkdirs("\(base)/\(dir)")
                for (i, (name, data)) in files.enumerated() {
                    say("Sending the picture to the card: \(i + 1) of \(files.count)")
                    try await f.store("\(base)/\(dir)/\(name)", data)
                    guard try await f.size("\(base)/\(dir)/\(name)") == data.count else {
                        throw Problem(description: "\(name) did not arrive whole on the card")
                    }
                }
            }
        }
        say("Saving it in the title list")
        let stamp = Pictures.stamp(files.isEmpty ? [("none", Data("\(Date().timeIntervalSince1970)".utf8))] : files)
        try await writer.put(t, rec.setting("media", Self.media(dir, shot, first: keep, stamp: stamp)))
        let local = sync.root.appendingPathComponent(dir)
        try? FileManager.default.removeItem(at: local)
        if let phone = files.first(where: { $0.0 == "shot-phone.jpg" })?.1 {
            try? FileManager.default.createDirectory(at: local, withIntermediateDirectories: true)
            try? phone.write(to: local.appendingPathComponent("shot-phone.jpg"), options: .atomic)
        }
        // what the record no longer names; left behind it would only take room
        var gone = [String]()
        if let oldShot, oldShot.hasPrefix("\(dir)/") { gone.append(String(oldShot.split(separator: "/").last!)) }
        if isOriginal { gone.append("first.webp") }
        gone.removeAll { g in files.contains { $0.0 == g } }
        if !gone.isEmpty { try? await ftp { f in for g in gone { try await f.delete("\(base)/\(dir)/\(g)") } } }
        sync.picturesChanged()
        await library.reloadIfChanged()
    }

    // MARK: - Disks

    private struct CardMmb: Mmb {
        let f: FTPClient
        let size: Int
        init(_ f: FTPClient) async throws {
            guard let s = try await f.size("/BEEB.MMB") else { throw DiskProblem(description: "no BEEB.MMB on the card") }
            self.f = f
            size = s
        }
        func read(_ at: Int, _ n: Int) async throws -> [UInt8] {
            let d = try await f.retrieveRange("/BEEB.MMB", offset: at, count: n)
            guard d.count == n else { throw DiskProblem(description: "the card gave \(d.count) of \(n) bytes") }
            return [UInt8](d)
        }
        func write(_ at: Int, _ data: [UInt8]) async throws {
            guard at + data.count <= size else { throw DiskProblem(description: "would write past the end of BEEB.MMB") }
            try await f.store("/BEEB.MMB", Data(data), offset: at)
            guard try await f.size("/BEEB.MMB") == size else {
                throw DiskProblem(description: "BEEB.MMB changed its size on the card: stop and look at the card")
            }
        }
    }

    private struct Titles: DiskTitles {
        let e: AcornEditor
        private func find(_ section: String, _ n: Int) -> CatalogTitle? {
            section == "disks" ? e.library.acornDisks[n] ?? e.library.acornAdding[n] : e.library.titles(section).first { $0.entry == n }
        }
        func sync() async { await e.fresh() }
        func taken() -> Set<Int> { Set(e.library.acornDisks.keys).union(e.library.acornAdding.keys) }
        func disk(_ n: Int) -> JSONValue? { find("disks", n)?.record }
        func put(_ rec: JSONValue) async throws {
            guard let section = rec["section"]?.string, let n = rec["entry"]?.int else { throw DiskProblem(description: "a record without its place") }
            var t = find(section, n)
            if t == nil {
                t = try CatalogTitle.fromRecord(section, TitleList.letter(rec["folder"]?.string), n, 0, rec)
                t!.libLetter = nil
                t!.libRev = 0
            }
            try await e.writer.put(t!, rec)
            await e.library.reloadIfChanged()
            if find(section, n) == nil { await e.fresh() }
        }
        func remove(_ section: String, _ n: Int) async throws {
            if let t = find(section, n) { _ = try await e.writer.remove(t) }
            await e.library.reloadIfChanged()
        }
        func newEntry(_ section: String) async throws -> Int { try await e.writer.newEntry(section) }
    }

    private func withDisks<T>(say: @escaping (String) -> Void, _ work: (AcornDiskAdder) async throws -> T) async throws -> T {
        try await KeepAwake.during {
            try await ftp { f in try await work(AcornDiskAdder(list: Titles(e: self), mmb: try await CardMmb(f), say: say)) }
        }
    }

    func addDisk(_ file: String, _ data: [UInt8], electron: Bool, name: String?, say: @escaping (String) -> Void) async throws -> String {
        try await withDisks(say: say) { try await $0.add(file, data, electron: electron, name: name, today: AcornTitleView.today()) }
    }

    func finishDisk(_ numbers: [Int], say: @escaping (String) -> Void) async throws -> String? {
        try await withDisks(say: say) { try await $0.finish(numbers) }
    }
}
