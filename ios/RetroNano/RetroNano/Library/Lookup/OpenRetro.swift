import Foundation

/// Finding a game's cover, screenshot, text and manual, as tools/fetch_media.py and Android's lookup/OpenRetro.kt:
/// OpenRetro has no API, so its public pages are read (the letter index to find the game, then the game page);
/// manuals come from the Internet Archive's amiga_games_manual collection. This part is pure (titles, matching, the
/// pages' HTML), so it is tested against the Python's answers; `Lookup` does the fetching.
enum OpenRetro {
    static let base = "https://openretro.org"
    static let archive = "https://archive.org"
    static let manualsItem = "amiga_games_manual"
    private static let docWords: Set<String> = ["manual", "quick", "reference", "card", "comic", "guide", "hint", "hints",
        "codes", "code", "copy", "map", "maps", "instructions", "booklet", "solution", "technical", "supplement",
        "addendum", "poster", "installation", "keyboard", "player", "players", "data", "user"]
    private static let langs = "(?:ENG|EN|DE|FR|IT|ES|NL|DK|SE|PL|PT|FI|NO)"
    private static let editionWords: Set<String> = ["deluxe", "special", "edition", "professional", "pro", "trilogy",
                                                    "collection", "enhanced"]
    private static let roman = ["i": "1", "ii": "2", "iii": "3", "iv": "4", "v": "5", "vi": "6", "vii": "7", "viii": "8"]
    private static let linkSites: [(String, String)] = [("hol.abime.net/", "Hall of Light"), ("lemonamiga.com", "Lemon Amiga"),
                                                        ("mobygames.com", "MobyGames"), ("wikipedia.org", "Wikipedia")]

    // MARK: - Regular expressions

    private static func rx(_ p: String, _ o: NSRegularExpression.Options = []) -> NSRegularExpression {
        try! NSRegularExpression(pattern: p, options: o)
    }

    private static func all(_ r: NSRegularExpression, _ s: String) -> [[String]] {
        let ns = s as NSString
        return r.matches(in: s, range: NSRange(location: 0, length: ns.length)).map { m in
            (0..<m.numberOfRanges).map { m.range(at: $0).location == NSNotFound ? "" : ns.substring(with: m.range(at: $0)) }
        }
    }

    private static func first(_ r: NSRegularExpression, _ s: String) -> [String]? { all(r, s).first }

    private static func replace(_ r: NSRegularExpression, _ s: String, _ template: String) -> String {
        r.stringByReplacingMatches(in: s, range: NSRange(location: 0, length: (s as NSString).length), withTemplate: template)
    }

    private static func contains(_ r: NSRegularExpression, _ s: String) -> Bool {
        r.firstMatch(in: s, range: NSRange(location: 0, length: (s as NSString).length)) != nil
    }

    /// The first element with the smallest key (a stable sort's first, as Kotlin's sortedBy().first()).
    private static func firstMin<T, K>(_ xs: [T], by key: (T) -> K, _ less: (K, K) -> Bool) -> T? {
        var best: (T, K)?
        for x in xs {
            let k = key(x)
            if best == nil || less(k, best!.1) { best = (x, k) }
        }
        return best?.0
    }

    // MARK: - Titles

    /// ASCII the way our file names spell it: Glücksrad -> Gluecksrad, Alien³ -> Alien3.
    static func fold(_ text: String) -> String {
        var t = text
        for (a, b) in [("ä", "ae"), ("ö", "oe"), ("ü", "ue"), ("Ä", "Ae"), ("Ö", "Oe"), ("Ü", "Ue"), ("ß", "ss")] {
            t = t.replacingOccurrences(of: a, with: b)
        }
        let d = t.decomposedStringWithCompatibilityMapping
        return String(String.UnicodeScalarView(d.unicodeScalars.filter { $0.properties.generalCategory != .nonspacingMark }))
    }

    private static let bracketsRx = rx(#"\[[^\]]*\]|\([^)]*\)"#)
    private static let articleRx = rx(#"^(.*?), (the|a|an|le|la|les|der|die|das)( - .*)?$"#, .caseInsensitive)
    private static let nonAlnumRx = rx("[^a-z0-9]+")
    private static let leadingArticleRx = rx("^(the|a|an) ")

    /// Comparison form of a title; bracketed tags ([AGA], (Virgin)) dropped unless `brackets`.
    static func norm(_ title: String, brackets: Bool = false) -> String {
        var t = brackets ? fold(title) : replace(bracketsRx, fold(title), " ")
        // "Bard's Tale II, The - The Destiny Knight" -> "The Bard's Tale II - ..."
        t = replace(articleRx, t.trimmingCharacters(in: .whitespacesAndNewlines), "$2 $1$3")
        t = t.lowercased().replacingOccurrences(of: "&", with: " and ").replacingOccurrences(of: "$", with: "s")
        t = replace(nonAlnumRx, t, " ")
        return replace(leadingArticleRx, t, "").trimmingCharacters(in: .whitespaces)
    }

    /// norm() with roman numerals as digits: Xenon II == Xenon 2.
    static func normNum(_ title: String, brackets: Bool = false) -> String {
        norm(title, brackets: brackets).split(separator: " ").map { roman[String($0)] ?? String($0) }.joined(separator: " ")
    }

    static func keys(_ title: String) -> Set<String> { [normNum(title), normNum(title, brackets: true)] }

    /// difflib.SequenceMatcher(None, a, b).ratio() (Ratcliff/Obershelp; no junk, as difflib for strings this short).
    static func ratio(_ a0: String, _ b0: String) -> Double {
        let a = Array(a0.unicodeScalars), b = Array(b0.unicodeScalars)
        if a.isEmpty && b.isEmpty { return 1 }
        func matches(_ alo: Int, _ ahi: Int, _ blo: Int, _ bhi: Int) -> Int {
            var bi = alo, bj = blo, size = 0
            // longest common block, earliest in a then in b (as find_longest_match)
            var prev = [Int](repeating: 0, count: bhi - blo + 1)
            if alo < ahi {
                for i in alo..<ahi {
                    var cur = [Int](repeating: 0, count: bhi - blo + 1)
                    if blo < bhi {
                        for j in blo..<bhi where a[i] == b[j] {
                            let k = prev[j - blo] + 1
                            cur[j - blo + 1] = k
                            if k > size { size = k; bi = i - k + 1; bj = j - k + 1 }
                        }
                    }
                    prev = cur
                }
            }
            if size == 0 { return 0 }
            return size + matches(alo, bi, blo, bj) + matches(bi + size, ahi, bj + size, bhi)
        }
        return 2.0 * Double(matches(0, a.count, 0, b.count)) / Double(a.count + b.count)
    }

    private static let digitsRx = rx(#"\d+"#)
    private static let yearVersionRx = rx(#"\b(19\d\d|v\d+( \d+)?)\b"#)

    private static func numbers(_ s: String) -> [String] { all(digitsRx, s).map { $0[0] } }

    /// Two normalised titles that are the same game spelt differently, but never a different number (Jet Set Willy 3
    /// != Jet Set Willy II) or a near-miss word (Fireball != Furball).
    static func similar(_ a0: String, _ b0: String) -> Bool {
        // years and versions don't make a different game: Paris Dakar 1990, Femme Fatale v2.0
        let a = replace(yearVersionRx, a0, " ").split(separator: " ").map(String.init)
        let b = replace(yearVersionRx, b0, " ").split(separator: " ").map(String.init)
        if numbers(a.joined(separator: " ")) != numbers(b.joined(separator: " ")) { return false }
        if a.joined() == b.joined() || a.sorted() == b.sorted() { return true }
        // one title is the other with a word or two added, in order: Hoyle's Official Book of Games == Hoyle Book of Games
        let (short, long) = a.count <= b.count ? (a, b) : (b, a)
        if long.count - short.count <= 2 {
            var at = 0
            var inOrder = true
            for w in short {
                guard let i = long[at...].firstIndex(of: w) else { inOrder = false; break }
                at = i + 1
            }
            if inOrder {
                var extra = long
                for w in short { if let i = extra.firstIndex(of: w) { extra.remove(at: i) } }
                if short.count >= 3 || Set(extra).isSubset(of: editionWords) { return true }
            }
        }
        return ratio(a.joined(separator: " "), b.joined(separator: " ")) >= 0.9
    }

    // MARK: - Pages

    private static let indexRx = rx(#"<a href="(/(?:amiga|game)/[^"]+)"[^>]*>.*?</a></div>([^<]+)<span"#, .dotMatchesLineSeparators)

    /// One letter's browse page: (title, path).
    static func parseIndex(_ page: String) -> [(String, String)] {
        all(indexRx, page).map { (unescape($0[2]).trimmingCharacters(in: .whitespacesAndNewlines), $0[1]) }
    }

    /// The letter page a title is on ("0" for digits and the rest).
    static func letterKey(_ c: String) -> String {
        guard let ch = c.first, ch.isLetter else { return "0" }
        return String(ch).lowercased()
    }

    struct Hit: Equatable {
        var path: String
        var title: String
        var exact: Bool
    }

    private static let mainSplitRx = rx(": | - ")

    /// The game among `entries` (its letter's, plus "The x" titles' x letter), as fetch_media.py find().
    static func find(_ entries: [(String, String)], title: String, aga: Bool) -> Hit? {
        let want = normNum(title)
        let wants = keys(title)
        let exact = entries.filter { !keys($0.0).isDisjoint(with: wants) }
        // prefer the [AGA] variant for AGA games and the plain one otherwise
        if let e = firstMin(exact, by: { $0.0.lowercased().contains("aga") != aga ? 1 : 0 }, <) {
            return Hit(path: e.1, title: e.0, exact: true)
        }
        // main titles only: our names often carry a subtitle the database leaves out; of several, the plain title,
        // else the one closest to the full title
        let main = normNum(title.components(separatedBy: " - ")[0])
        let mains = entries.filter { normNum(replace(mainSplitRx, $0.0, "\u{1}").components(separatedBy: "\u{1}")[0]) == main }
        if let m = firstMin(mains, by: { (normNum($0.0) != main ? 1 : 0, -ratio(want, normNum($0.0))) }, { $0 < $1 }) {
            return Hit(path: m.1, title: m.0, exact: false)
        }
        let close = entries.filter { similar(want, normNum($0.0)) }
        if let c = firstMin(close, by: { -ratio(want, normNum($0.0)) }, <) {
            return Hit(path: c.1, title: c.0, exact: false)
        }
        return nil
    }

    struct Game: Equatable {
        var year: String?
        var publisher: String?
        var developer: String?
        var description: String
        var coverID: String?
        var shotID: String?
        var links: [(String, String)]

        static func == (a: Game, b: Game) -> Bool {
            a.year == b.year && a.publisher == b.publisher && a.developer == b.developer && a.description == b.description
                && a.coverID == b.coverID && a.shotID == b.shotID && a.links.map(\.0) == b.links.map(\.0)
                && a.links.map(\.1) == b.links.map(\.1)
        }

        func link(_ site: String) -> String? { links.first { $0.0 == site }?.1 }
    }

    private static let infoRx = rx(#"<div class="game-info-row"><span>([^<:]+):</span>(.*?)</div>"#)
    private static let coverRx = rx(#"<img src="/image/([0-9a-f]+)\?[^"]*" alt="front image""#)
    private static let shotRx = rx(#"<a href="/image/([0-9a-f]+)\?s=2x" data-rel="#)
    private static let aboutRx = rx(#"<div class='game-about'>(.*?)</div>"#, .dotMatchesLineSeparators)
    private static let paraRx = rx(#"<p>(.*?)</p>"#, .dotMatchesLineSeparators)
    private static let linkRx = rx(#"<a href="(https?://[^"]+)"><img src=/images/link_"#)

    /// A game page's details, as fetch_media.py scrape().
    static func parseGame(_ page: String) -> Game {
        var info = [String: String]()
        for m in all(infoRx, page) { info[m[1].trimmingCharacters(in: .whitespaces).lowercased()] = strip(m[2]) }
        let cover = first(coverRx, page)?[1]
        let shots = all(shotRx, page).map { $0[1] }
        let paras = first(aboutRx, page).map { a in all(paraRx, a[1]).map { strip($0[1]) } } ?? []
        var links = [(String, String)]()
        for m in all(linkRx, page) {
            let href = m[1]
            for (marker, site) in linkSites where href.contains(marker) && !links.contains(where: { $0.0 == site })
                && !href.hasSuffix("/review") {
                links.append((site, href.hasPrefix("http://") ? "https://" + href.dropFirst(7) : href))
            }
        }
        func real(_ id: String?) -> String? { id.flatMap { $0.allSatisfy { $0 == "0" } ? nil : $0 } }  // all-zero: no picture
        return Game(year: info["year"], publisher: info["publisher"], developer: info["developer"],
                    description: paras.filter { !$0.isEmpty }.joined(separator: "\n\n"),
                    coverID: real(cover), shotID: shots.first { real($0) != nil }, links: links)
    }

    private static let tagRx = rx("<[^>]+>")
    private static let entityRx = rx(#"&(#x[0-9a-fA-F]+|#\d+|amp|lt|gt|quot|apos|nbsp|#39);"#)

    /// Tags out, HTML entities decoded, trimmed (fetch_media.py text()).
    static func strip(_ fragment: String) -> String {
        unescape(replace(tagRx, fragment, "")).trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// html.unescape for what these pages hold: named basics and numeric entities.
    static func unescape(_ s: String) -> String {
        let ns = s as NSString
        var out = ""
        var at = 0
        for m in entityRx.matches(in: s, range: NSRange(location: 0, length: ns.length)) {
            out += ns.substring(with: NSRange(location: at, length: m.range.location - at))
            let e = ns.substring(with: m.range(at: 1))
            switch e {
            case "amp": out += "&"
            case "lt": out += "<"
            case "gt": out += ">"
            case "quot": out += "\""
            case "apos", "#39": out += "'"
            case "nbsp": out += "\u{A0}"
            default:
                let cp = e.hasPrefix("#x") ? UInt32(e.dropFirst(2), radix: 16) : UInt32(e.dropFirst())
                if let cp, let u = Unicode.Scalar(cp) { out.unicodeScalars.append(u) } else { out += ns.substring(with: m.range) }
            }
            at = m.range.location + m.range.length
        }
        return out + ns.substring(from: at)
    }

    // MARK: - Manuals

    private static let docRx = rx("^(.*?)-?(\(langs)(?:-\(langs))*)$")
    private static let notesRx = rx(#"\(([^)]+)\)"#)
    private static let cdRx = rx("cd32|cdtv", .caseInsensitive)
    private static let endsInDigitRx = rx(#"\d$"#)

    /// ("Manual (US version)", true) for "Lemmings (US version) - Manual-ENG.zip": the document type, the edition tags
    /// in the name, other languages if any, and whether there is an English version.
    static func docLabel(_ name: String) -> (String, Bool) {
        let parts = String(name.dropLast(4)).components(separatedBy: " - ")
        guard let m = first(docRx, parts.last!) else { return (parts.last!, false) }
        let m1 = m[1].trimmingCharacters(in: .whitespaces)
        let doc = !m1.isEmpty ? m1 : parts.count > 1 ? parts[parts.count - 2] : "Document"
        let ls = m[2].components(separatedBy: "-")
        let before = m1.isEmpty ? parts.dropLast(2) : parts.dropLast(1)
        var notes = all(notesRx, before.joined(separator: " - ")).map { $0[1] }
        for w in ["CD32", "CDTV"] where contains(rx("\\b\(w)\\b"), name) && !notes.contains(w) { notes.append(w) }
        if ls != ["ENG"] && ls != ["EN"] { notes.append(ls.count <= 2 ? ls.joined(separator: "/") : "multilingual") }
        return (notes.isEmpty ? doc : "\(doc) (\(notes.joined(separator: ", ")))", ls.contains { $0 == "ENG" || $0 == "EN" })
    }

    /// Manual zips for a game: the name must be the game's title (full, or main title without subtitle) followed only
    /// by a document type, so "Lemmings" never takes "Lemmings 2 - Manual". Best first.
    static func manualsFor(_ title: String, _ names: [String]) -> [(String, String)] {
        let titles = [normNum(title), normNum(title.components(separatedBy: " - ")[0])]
        var seen = Set<String>()
        let uniqueTitles = titles.filter { seen.insert($0).inserted }
        var hits = [(String, String)]()
        for n in names {
            let (doc, english) = docLabel(n)
            guard english else { continue }
            let nn = normNum(String(n.dropLast(4)))
            for t in uniqueTitles where nn.hasPrefix("\(t) ") {
                var rest = nn.dropFirst(t.count + 1).split(separator: " ").map(String.init)
                if rest.first == "1", !contains(endsInDigitRx, t) { rest.removeFirst() }
                if let f = rest.first, f == "cd32" || f == "cdtv" { rest.removeFirst() }
                if let f = rest.first, docWords.contains(f) || f == "eng" || f == "en" { hits.append((n, doc)); break }
            }
        }
        // floppy editions first, plain manuals before other documents
        func key(_ h: (String, String)) -> [Int] {
            [contains(cdRx, h.0) ? 1 : 0, h.0.lowercased().contains("another") ? 1 : 0,
             h.1.hasPrefix("Manual") ? 0 : 1, h.1.contains("(") ? 1 : 0]
        }
        return hits.enumerated().sorted { x, y in
            let (kx, ky) = (key(x.element), key(y.element))
            if kx != ky { return kx.lexicographicallyPrecedes(ky) }
            if x.element.0 != y.element.0 { return x.element.0 < y.element.0 }
            return x.offset < y.offset
        }.map(\.element)
    }

    private static let pdfRx = rx(#"href="[^"]*/([^"/]+\.pdf)""#, .caseInsensitive)

    /// The PDF's name inside a manual zip's listing page (the Archive serves zip members).
    static func pdfInZipPage(_ page: String) -> String? { first(pdfRx, page)?[1] }
}
