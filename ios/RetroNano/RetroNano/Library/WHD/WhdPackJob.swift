import Foundation
import Observation

/// New WHDLoad game / Add WHDLoad version on the phone (web/server.py whdpack_prepare / whdpack_install /
/// whdpack_state; Android's WhdPackJob): one install at a time per system, kept in its session so leaving the page
/// doesn't lose it. Read a pack (from grandis or a file on the phone), then Install: the pack and its install floppy to
/// the card, the Networking Workbench booted with the floppy in DF0; the Amiga fetches the pack over PPP and unpacks
/// it onto games.hdf. When the floppy says done, the title gets its whd block (a new game: a new record).
@MainActor
@Observable
final class WhdPackJob {
    enum Phase { case idle, reading, ready, installing, running, done, failed }

    private(set) var phase = Phase.idle
    /// What is happening now / what happened.
    private(set) var status = ""
    private(set) var pack: WhdPack.Pack?
    /// The title it is for (Add WHDLoad version), or nil with `newName` (New WHDLoad game).
    private(set) var title: CatalogTitle?
    private(set) var newName: String?
    private(set) var letter = ""
    private(set) var startedAt = Date()
    /// The title's key once done (to open its page).
    private(set) var doneKey: String?
    @ObservationIgnored private var data: [UInt8]?

    var busy: Bool { phase == .reading || phase == .installing || phase == .running }
    var dir: String { pack.map { "\(letter)/\($0.drawer)" } ?? "" }
    var minutes: Int { pack.map { max(1, Int((Double($0.size) / 9000 / 60 + 0.5).rounded())) } ?? 0 }
    var name: String { title?.title ?? newName ?? "" }

    func forTitle(_ t: CatalogTitle?, newName: String?) {
        guard !busy else { return }
        if t?.id != title?.id || newName != self.newName { pack = nil; data = nil; phase = .idle; status = "" }
        title = t
        self.newName = newName
    }

    func reset() {
        guard !busy else { return }
        phase = .idle; status = ""; pack = nil; data = nil; doneKey = nil
    }

    /// The checks web/server.py whdpack_title / whdpack_prepare make; nil when fine.
    private func refuse(_ library: Library) -> String? {
        if let t = title {
            if let w = t.whd { return "\(t.title) already has a WHDLoad version (\(w.dir ?? "?"))." }
            return nil
        }
        let n = (newName ?? "").trimmingCharacters(in: .whitespaces)
        if n.isEmpty || n.count > 80 || n.contains(where: { "/:\\\"".contains($0) }) { return "Give the game a name (no / : \\ or \")." }
        if library.titles("games").contains(where: { $0.title.caseInsensitiveCompare(n) == .orderedSame }) {
            return "\(n) is already in the list: use Add WHDLoad version on its page."
        }
        return nil
    }

    /// Reads a pack: `path` on grandis, or `bytes` of a file chosen on the phone (`chosenName`).
    func prepare(_ library: Library, path: String?, bytes: [UInt8]?, chosenName: String?) async {
        guard !busy else { return }
        if let why = refuse(library) { phase = .failed; status = why; return }
        phase = .reading
        pack = nil
        do {
            let b: [UInt8], n: String
            if let path {
                let file = String(path.split(separator: "/").last ?? "")
                status = "Fetching \(file) from grandis..."
                b = try await KeepAwake.during {
                    try await WhdPack.grandisGet(path) { got in self.status = "Fetching \(file): \(got / 1024) KB" }
                }
                n = file
            } else {
                guard let bytes else { throw WhdPack.Failure(description: "no pack given") }
                b = bytes
                n = chosenName ?? ""
            }
            status = "Reading the pack..."
            let p = try await Task.detached(priority: .userInitiated) { try WhdPack.read(b, filename: n) }.value
            let l = title?.folder ?? WhdPack.letterOf(name)
            let d = "\(l)/\(p.drawer)"
            let clash = (library.index?.sections ?? []).flatMap { library.titles($0.id) }
                .filter { $0.whd?.dir?.caseInsensitiveCompare(d) == .orderedSame }.map(\.title)
            if !clash.isEmpty { throw WhdPack.Failure(description: "DH1:\(d) is already used by \(clash.joined(separator: ", "))") }
            data = b
            letter = l
            pack = p
            phase = .ready
            status = ""
        } catch {
            phase = .failed
            status = (error is WhdPack.Failure ? "" : "Could not read it: ") + "\(error)"
        }
    }

    /// Sends the pack and its floppy to the card and boots the Networking Workbench with it; then watches for the result
    /// every 10 s (up to 40 minutes) and writes the whd block.
    func install(_ library: Library, shell: ShellRunner, writer: TitleListWriter, host: String,
                 machines: [String: [String: Int]]) async {
        guard let p = pack, let b = data, !busy else { return }
        guard let net = library.titles("workbench").first(where: { $0.title == WhdPack.netWorkbench }) else {
            phase = .failed
            status = "This system has no '\(WhdPack.netWorkbench)' in its Workbench list."
            return
        }
        phase = .installing
        do {
            try await KeepAwake.during {
                status = "Making the install floppy..."
                guard let crcURL = Bundle.main.url(forResource: "crc", withExtension: nil) else {
                    throw WhdPack.Failure(description: "the app has no crc tool in it")
                }
                let crc = [UInt8](try Data(contentsOf: crcURL))
                let cache = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
                    .appendingPathComponent("amiga-tools")
                let lha = try await WhdPack.lhaTool(cache: cache)
                let (letter, title) = (self.letter, self.name)
                let adf = try await Task.detached(priority: .userInitiated) {
                    try WhdPack.disk(p, letter: letter, title: title, crcTool: crc, lhaTool: lha)
                }.value
                // the floppy's file may be in DF0 from a last install: hold the Amiga and eject it before replacing it
                status = "Holding the Amiga, DF0 out..."
                let r = await shell.run(["reset hold", "eject 0"], stopWhen: nil)
                if r.failure != nil || r.replies.count != 2 || r.replies.contains(where: Steps.failed) {
                    _ = await shell.run(["reset release"], stopWhen: nil)
                    throw WhdPack.Failure(description: "the system did not take 'reset hold' / 'eject 0': nothing was changed")
                }
                do {
                    let ftp = FTPClient(host: host)
                    defer { ftp.close() }
                    try await ftp.connect()
                    try await ftp.mkdirs("/\(WhdPack.cardDir)")
                    for (path, bytes, what) in [(WhdPack.cardPack, b, "the pack"), (WhdPack.cardFloppy, adf, "the install floppy")] {
                        let kb = bytes.count / 1024
                        try await ftp.store("/\(path)", Data(bytes)) { n in
                            self.status = n < bytes.count ? "Copying \(what) to the card: \(n / 1024) of \(kb) KB"
                                : "Copying \(what): waiting for the card..."
                        }
                        guard try await ftp.size("/\(path)") == bytes.count else {
                            throw WhdPack.Failure(description: "\(path) did not arrive whole on the card")
                        }
                    }
                } catch {
                    _ = await shell.run(["reset release"], stopWhen: nil)     // never left held
                    throw error
                }
                status = "Booting \(WhdPack.netWorkbench) with the install floppy..."
                var game = net.playTitle()
                game.title = "\(name) (WHDLoad install)"
                game.entry = nil
                game.disks = [WhdPack.cardFloppy]
                game.options = (net.options ?? [:]).merging(["P": 0]) { _, b in b }
                game.save = false
                let log = await Steps.play(game, on: shell, machines: machines)
                guard log.ok else {
                    throw WhdPack.Failure(description: "Play failed: " + log.lines.suffix(3).joined(separator: " "))
                }
            }
            phase = .running
            startedAt = Date()
            status = "The Amiga fetches the pack over the network and unpacks it into DH1:\(dir) (about \(minutes) min plus "
                + "the boot): watch its screen. The game starts when it is done."
        } catch {
            phase = .failed
            status = "\(error)"
            return
        }
        await watch(library, writer: writer, host: host)
    }

    private func watch(_ library: Library, writer: TitleListWriter, host: String) async {
        let until = startedAt.addingTimeInterval(40 * 60)
        while phase == .running, Date() < until {
            try? await Task.sleep(for: .seconds(10))
            guard await UpdateFloppy.check(host: host, adf: WhdPack.cardFloppy) == .done else { continue }
            let ftp = FTPClient(host: host)
            let adf: Data
            do {
                try await ftp.connect()
                adf = try await ftp.retrieveData("/\(WhdPack.cardFloppy)")
                ftp.close()
            } catch {
                ftp.close()
                continue
            }
            let (ok, why) = WhdPack.result([UInt8](adf))
            guard let ok else { continue }
            if !ok { phase = .failed; status = "The install did not work: \(why)"; return }
            do {
                status = "Installed: putting it in the title list..."
                try await finish(library, writer: writer)
                phase = .done
                status = "Installed in DH1:\(dir). Play WHDLoad is on its page."
            } catch {
                phase = .failed
                status = "Installed in DH1:\(dir), but not put in the title list: \(error). Try Add WHDLoad version again "
                    + "later (it will say the drawer is there) or add it from the web launcher."
            }
            return
        }
        if phase == .running { phase = .failed; status = "No result from the Amiga after 40 minutes: look at its screen." }
    }

    private func finish(_ library: Library, writer: TitleListWriter) async throws {
        guard let p = pack else { return }
        let block = WhdPack.whdBlock(p, letter: letter)
        if let t = title {
            let now = library.current(t) ?? t
            guard let rec = now.record else { throw WhdPack.Failure(description: "\(t.title) has no record in the list") }
            try await writer.put(now, rec.setting("whd", block))
            doneKey = t.key
        } else {
            // a new game: its record (no disks of its own, only the WHDLoad version), as a title added on this system
            let n = (newName ?? "").trimmingCharacters(in: .whitespaces)
            let entry = try await writer.newEntry("games")
            let key = "\(letter)/\(n)"
            let rec = JSONValue.object([
                ("title", .string(n)), ("entry", .number("\(entry)")), ("section", .string("games")),
                ("folder", .string(letter)), ("key", .string(key)), ("lang", .string("en")), ("aga", .bool(p.aga)),
                ("disks", .array([])), ("added", .bool(true)), ("whd", block),
            ])
            var t = try CatalogTitle.fromRecord("games", letter, entry, 0, rec)
            t.libLetter = nil
            t.libRev = 0
            try await writer.put(t, rec)
            doneKey = key
        }
        await library.reloadIfChanged()
    }
}
