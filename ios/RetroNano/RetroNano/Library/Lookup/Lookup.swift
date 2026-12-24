import Foundation

/// Looks a game up for Add (as the web launcher's "Look up: cover, screenshot, text, manual", tools/fetch_media.py and
/// Android's lookup/Lookup.kt): OpenRetro's letter index and game page, its cover and first screenshot, Wikipedia's
/// summary when OpenRetro has no text, and the first English manual in the Internet Archive's collection. Polite: one
/// request a second, the index pages and the manual list fetched once per run of the app.
actor Lookup {
    static let shared = Lookup()

    private static let agent = "amiga-tango/1.0 (personal game launcher; one request per second)"
    private var nextSlot = Date.distantPast
    private var indexes: [String: [(String, String)]] = [:]
    private var manualNames: [String]?

    struct Found {
        /// "exact", or "approximate: <OpenRetro's title>"; nil when OpenRetro has no such game.
        var match: String?
        var source: String?
        var year: String?
        var publisher: String?
        var developer: String?
        var description: String?
        var cover: Data?
        var shot: Data?
        /// The manual's PDF and its label ("Manual", "Manual (US version)").
        var manualURL: String?
        var manualLabel: String?

        var nothing: Bool { match == nil && manualURL == nil }
    }

    struct HTTPFailure: Error, CustomStringConvertible { var description: String }

    /// One request, at least a second after the one before (a slot is taken before waiting, so calls never bunch up);
    /// 429 and 5xx are tried again after 5 and 15 s.
    private func get(_ url: String) async throws -> Data {
        guard let u = URL(string: url) else { throw HTTPFailure(description: "bad address \(url)") }
        var backoff: [Double] = [5, 15]
        while true {
            let start = max(Date(), nextSlot)
            nextSlot = start.addingTimeInterval(1)
            let wait = start.timeIntervalSinceNow
            if wait > 0 { try await Task.sleep(for: .seconds(wait)) }
            var req = URLRequest(url: u, timeoutInterval: 30)
            req.setValue(Self.agent, forHTTPHeaderField: "User-Agent")
            let (data, resp) = try await URLSession.shared.data(for: req)
            let code = (resp as? HTTPURLResponse)?.statusCode ?? 0
            if code == 200 { return data }
            if code == 429 || code >= 500, !backoff.isEmpty {
                try await Task.sleep(for: .seconds(backoff.removeFirst()))
                continue
            }
            throw HTTPFailure(description: "\(url): HTTP \(code)")
        }
    }

    private func text(_ url: String) async throws -> String { String(decoding: try await get(url), as: UTF8.self) }

    private func index(_ letter: String) async throws -> [(String, String)] {
        let key = OpenRetro.letterKey(letter)
        if let l = indexes[key] { return l }
        // unpublished=1: OpenRetro leaves "unpublished" entries off its letter pages unless asked
        let list = OpenRetro.parseIndex(try await text("\(OpenRetro.base)/browse/amiga/\(key)?unpublished=1"))
        indexes[key] = list
        return list
    }

    private func manuals() async throws -> [String] {
        if let m = manualNames { return m }
        let data = try await get("\(OpenRetro.archive)/metadata/\(OpenRetro.manualsItem)")
        let o = try JSONSerialization.jsonObject(with: data) as? [String: Any]
        let names = (o?["files"] as? [[String: Any]] ?? []).compactMap { $0["name"] as? String }
            .filter { $0.lowercased().hasSuffix(".zip") }
        manualNames = names
        return names
    }

    /// urllib.parse.quote (safe "/").
    static func quote(_ s: String) -> String {
        var out = ""
        for b in s.utf8 {
            let c = Character(Unicode.Scalar(b))
            if c.isASCII, c.isLetter || c.isNumber || "_.-~/".contains(c) { out.append(c) }
            else { out += String(format: "%%%02X", b) }
        }
        return out
    }

    /// Everything found for `title` (`folder`: its letter); `say` hears each step. A part that fails is left out.
    func game(_ title: String, folder: String, aga: Bool, say: @escaping @Sendable (String) async -> Void = { _ in }) async throws -> Found {
        await say("Looking for \(title) on OpenRetro...")
        var entries = try await index(folder)
        // OpenRetro files "The Ancient Art of War in the Skies" under A: look there too
        if let r = title.range(of: #"^(?i:the)\s+\w"#, options: .regularExpression) {
            let l = String(title[r].last!)
            if l.lowercased() != String(folder.prefix(1)).lowercased() { entries += try await index(l) }
        }
        let hit = OpenRetro.find(entries, title: title, aga: aga)
        var g: OpenRetro.Game?
        var cover: Data?
        var shot: Data?
        if let hit {
            await say("Found \(hit.title): reading its page...")
            let game = OpenRetro.parseGame(try await text(OpenRetro.base + hit.path))
            g = game
            if let id = game.coverID {
                await say("Fetching the cover...")
                cover = try? await get("\(OpenRetro.base)/image/\(id)?w=200&h=266&t=lbcover&f=jpg")
            }
            if let id = game.shotID {
                await say("Fetching the screenshot...")
                shot = try? await get("\(OpenRetro.base)/image/\(id)?s=2x")
            }
        }
        var description = g?.description.isEmpty == false ? g?.description : nil
        // no OpenRetro description: Wikipedia's summary, via OpenRetro's exact link
        if description == nil, let wiki = g?.link("Wikipedia") {
            var w = wiki
            while w.hasSuffix("/") { w.removeLast() }
            let page = w.range(of: "/wiki/", options: .backwards).map { String(w[$0.upperBound...]) } ?? w
            if let data = try? await get("https://en.wikipedia.org/api/rest_v1/page/summary/\(page)"),
               let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any], o["type"] as? String == "standard" {
                description = o["extract"] as? String
            }
        }
        await say("Looking for a manual...")
        var manualURL: String?
        var manualLabel: String?
        if let names = try? await manuals() {
            for (zip, label) in OpenRetro.manualsFor(title, names).prefix(4) {
                let base = "\(OpenRetro.archive)/download/\(OpenRetro.manualsItem)/\(Self.quote(zip))/"
                guard let page = try? await text(base), let pdf = OpenRetro.pdfInZipPage(page) else { continue }
                manualURL = base + pdf
                manualLabel = label
                break
            }
        }
        return Found(match: hit.map { $0.exact ? "exact" : "approximate: \($0.title)" }, source: hit.map { OpenRetro.base + $0.path },
                     year: g?.year, publisher: g?.publisher, developer: g?.developer, description: description,
                     cover: cover, shot: shot, manualURL: manualURL, manualLabel: manualLabel)
    }
}
