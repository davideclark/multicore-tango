import Foundation

/// "Check for WHDLoad updates" on the phone: `WhdCheck.plan` on this phone's copy of the list, then each new update
/// floppy to the card by FTP and its record by `lib put`, then system.json's whdload.checked moves on. As
/// tools/whdcheck.py run() and Android's WhdChecker.
@MainActor
final class WhdChecker {
    private let host: String
    private let sync: LibrarySync
    private let writer: TitleListWriter

    init(host: String, sync: LibrarySync, writer: TitleListWriter) {
        self.host = host
        self.sync = sync
        self.writer = writer
    }

    private func records() -> [WhdCheck.Rec] {
        var out = [WhdCheck.Rec]()
        for (key, _) in sync.local().keys {
            guard let text = try? String(contentsOf: sync.url("\(key).txt"), encoding: .utf8) else { continue }
            let parts = key.split(separator: "/").map(String.init)
            guard parts.count == 2 else { continue }
            for l in TitleList.parseLetterFile(text) {
                if let rec = try? JSONValue.parse(l.json) {
                    out.append(WhdCheck.Rec(section: parts[0], letter: parts[1], entry: l.entry, rev: l.rev, record: rec))
                }
            }
        }
        return out
    }

    private func system() -> JSONValue? {
        (try? String(contentsOf: sync.url("system.json"), encoding: .utf8)).flatMap { try? JSONValue.parse($0) }
    }

    nonisolated static func fetch(_ url: String) async throws -> Data {
        guard let u = URL(string: url) else { throw WhdCheck.Failure(description: "bad address \(url)") }
        var req = URLRequest(url: u, timeoutInterval: 60)
        req.setValue("nanomig-launcher (WHDLoad update check)", forHTTPHeaderField: "User-Agent")
        let (data, resp) = try await URLSession.shared.data(for: req)
        let code = (resp as? HTTPURLResponse)?.statusCode ?? 0
        guard code == 200 else { throw WhdCheck.Failure(description: "\(url): HTTP \(code)") }
        return data
    }

    private func putFloppy(_ path: String, _ data: [UInt8]) async throws {
        let ftp = FTPClient(host: host)
        defer { ftp.close() }
        try await ftp.connect()
        let dir = path.split(separator: "/").dropLast().joined(separator: "/")
        if !dir.isEmpty { try await ftp.mkdirs("/\(dir)") }
        try await ftp.store("/\(path)", Data(data))
        guard try await ftp.size("/\(path)") == data.count else {
            throw WhdCheck.Failure(description: "\(path) did not arrive whole on the card")
        }
    }

    /// Returns the offers' texts; `say` gets the progress lines.
    @discardableResult
    func run(say: @escaping (String) -> Void) async throws -> [String] {
        _ = await sync.sync(host: host)                 // the list as it is now
        guard let sys = system() else { throw WhdCheck.Failure(description: "this phone has no copy of the title list yet") }
        guard let checked = sys["whdload"]?["checked"]?.string else {
            throw WhdCheck.Failure(description: "the title list does not say when it was last checked (system.json "
                                   + "whdload.checked): run tools/refresh_whdload_installs.py --send on the PC once")
        }
        let page = try await Self.fetch(WhdCheck.changesURL)
        let recs = records()
        let (newChecked, offers) = try await WhdCheck.plan(recs, checked: checked, page: page, get: Self.fetch, say: say)
        var bad = 0
        for o in offers {
            say("New slave: \(o.text)")
            guard let path = o.newRecord["whd"]?["update"]?["adf"]?.string else { continue }
            try await putFloppy(path, o.floppy)
            do {
                let t = try CatalogTitle.fromRecord(o.rec.section, o.rec.letter, o.rec.entry, o.rec.rev, o.rec.record)
                try await writer.put(t, o.newRecord)
            } catch let e as TitleListWriter.Changed {
                bad += 1
                say("  not put (\(e.description)): \(o.text)")
            }
        }
        if bad > 0 {
            say("\(bad) title(s) changed on another device meanwhile: check again")
        } else if newChecked != checked {
            let now = system() ?? sys
            let w = now["whdload"] ?? .object([])
            try await writer.putSystem(now.setting("whdload", w.setting("checked", .string(newChecked))))
        }
        say("\(offers.count - bad) new slave update(s) offered; checked up to \(bad > 0 ? checked : newChecked)")
        return offers.map(\.text)
    }
}
