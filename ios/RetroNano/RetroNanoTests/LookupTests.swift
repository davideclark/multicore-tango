import XCTest
@testable import RetroNano

/// The look-ups' title matching and page reading, with the answers tools/fetch_media.py gives (2026-12-14), as
/// Android's LookupTest. The live test runs with LOOKUP_LIVE=1 in the test environment (it uses the network).
final class LookupTests: XCTestCase {
    func testNorms() {
        let cases = [
            ["Bard's Tale II, The - The Destiny Knight", "bard s tale ii the destiny knight", "bard s tale 2 the destiny knight", "bard s tale 2 the destiny knight"],
            ["Xenon II - Megablast", "xenon ii megablast", "xenon 2 megablast", "xenon 2 megablast"],
            ["Glücksrad", "gluecksrad", "gluecksrad", "gluecksrad"],
            ["Alien³", "alien3", "alien3", "alien3"],
            ["Lemmings [AGA]", "lemmings", "lemmings", "lemmings aga"],
            ["Spy vs. Spy & Co", "spy vs spy and co", "spy vs spy and co", "spy vs spy and co"],
            ["$100,000 Pyramid", "s100 000 pyramid", "s100 000 pyramid", "s100 000 pyramid"],
            ["The Ancient Art of War in the Skies", "ancient art of war in the skies", "ancient art of war in the skies", "ancient art of war in the skies"],
            ["Turrican (Rainbow Arts)", "turrican", "turrican", "turrican rainbow arts"],
        ]
        for c in cases {
            XCTAssertEqual(OpenRetro.norm(c[0]), c[1], c[0])
            XCTAssertEqual(OpenRetro.normNum(c[0]), c[2], c[0])
            XCTAssertEqual(OpenRetro.normNum(c[0], brackets: true), c[3], c[0])
        }
    }

    func testSimilarAndRatio() {
        let cases: [(String, String, Bool)] = [
            ("jet set willy 3", "jet set willy 2", false), ("fireball", "furball", false), ("paris dakar 1990", "paris dakar", true),
            ("hoyles official book of games", "hoyle book of games", false), ("kick off 2", "kick off 2 deluxe edition", true),
            ("lemmings", "lemmings", true), ("chaos engine", "the chaos engine", false),
            ("sensible soccer", "sensible world of soccer", false), ("pinball dreams", "pinball dreamz", true),
        ]
        for (a, b, want) in cases { XCTAssertEqual(OpenRetro.similar(a, b), want, "\(a) / \(b)") }
        XCTAssertEqual(OpenRetro.ratio("pinball dreams", "pinball dreamz"), 0.9285714285714286, accuracy: 1e-12)
        XCTAssertEqual(OpenRetro.ratio("abcd", "bcde"), 0.75, accuracy: 1e-12)
        XCTAssertEqual(OpenRetro.ratio("xenon 2 megablast", "xenon 2"), 0.5833333333333334, accuracy: 1e-12)
    }

    private let docs = ["Lemmings (US version) - Manual-ENG.zip", "3D Pool (another) - Manual-ENG.zip", "5th Gear - Manual-DE-ENG-FR.zip",
                        "Speedball 2 CD32 - Manual-ENG.zip", "Lemmings 2 - Manual-ENG.zip", "Lemmings - Quick Reference Card-ENG.zip",
                        "Lemmings - Manual-DE.zip", "Shadow of the Beast 1 - Manual-ENG.zip", "Lemmings-ENG.zip"]

    func testManuals() {
        let labels = docs.map(OpenRetro.docLabel)
        XCTAssertEqual(labels.map(\.0), ["Manual (US version)", "Manual (another)", "Manual (multilingual)", "Manual (CD32)", "Manual",
                                        "Quick Reference Card", "Manual (DE)", "Manual", "Lemmings"])
        XCTAssertEqual(labels.map(\.1), [true, true, true, true, true, true, false, true, true])
        let l = OpenRetro.manualsFor("Lemmings", docs)
        XCTAssertEqual(l.map(\.0), ["Lemmings (US version) - Manual-ENG.zip", "Lemmings - Quick Reference Card-ENG.zip", "Lemmings-ENG.zip"])
        XCTAssertEqual(l.map(\.1), ["Manual (US version)", "Quick Reference Card", "Lemmings"])
        XCTAssertEqual(OpenRetro.manualsFor("Shadow of the Beast", docs).map(\.0), ["Shadow of the Beast 1 - Manual-ENG.zip"])
        XCTAssertEqual(OpenRetro.manualsFor("Speedball 2", docs).map(\.1), ["Manual (CD32)"])
    }

    func testEntities() {
        XCTAssertEqual(OpenRetro.unescape("Tom &amp; Jerry&#39;s &quot;Bros&quot; &#xe9;"), "Tom & Jerry's \"Bros\" é")
    }

    func testPages() {
        let index = #"<div><a href="/amiga/lemmings" class="x"><img></a></div>Lemmings <span>1991</span>"#
            + #"<div><a href="/game/lemmings-2" ><b>x</b></a></div>Lemmings 2: The Tribes<span>"#
        let entries = OpenRetro.parseIndex(index)
        XCTAssertEqual(entries.map(\.0), ["Lemmings", "Lemmings 2: The Tribes"])
        XCTAssertEqual(OpenRetro.find(entries, title: "Lemmings", aga: false), OpenRetro.Hit(path: "/amiga/lemmings", title: "Lemmings", exact: true))
        XCTAssertEqual(OpenRetro.find(entries, title: "Lemmings 2 - The Tribes", aga: false)?.path, "/game/lemmings-2")
        let page = #"<div class="game-info-row"><span>Year:</span>1991</div><div class="game-info-row"><span>Publisher:</span><a>Psygnosis</a></div>"#
            + #"<img src="/image/0000?w=1" alt="front image"><a href="/image/00ab?s=2x" data-rel="x">"#
            + "<div class='game-about'><p>Save the <b>lemmings</b> &amp; more.</p>\n<p></p></div>"
            + #"<a href="http://en.wikipedia.org/wiki/Lemmings_(video_game)"><img src=/images/link_w.png>"#
        let g = OpenRetro.parseGame(page)
        XCTAssertEqual(g.year, "1991")
        XCTAssertEqual(g.publisher, "Psygnosis")
        XCTAssertNil(g.coverID)                     // all zeros: no picture
        XCTAssertEqual(g.shotID, "00ab")
        XCTAssertEqual(g.description, "Save the lemmings & more.")
        XCTAssertEqual(g.link("Wikipedia"), "https://en.wikipedia.org/wiki/Lemmings_(video_game)")
        XCTAssertEqual(OpenRetro.letterKey("3D Pool"), "0")
        XCTAssertEqual(Lookup.quote("Lemmings (US) - Manual-ENG.zip"), "Lemmings%20%28US%29%20-%20Manual-ENG.zip")
    }

    /// The whole look-up against the real sites: OpenRetro, its pictures, the Archive's manuals.
    func testLiveLemmings() async throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["LOOKUP_LIVE"] == "1", "set LOOKUP_LIVE=1 to look a game up for real")
        let f = try await Lookup.shared.game("Lemmings", folder: "L", aga: false) { print($0) }
        print(f.match ?? "-", f.year ?? "-", f.publisher ?? "-", f.manualURL ?? "-", f.description?.prefix(80) ?? "-")
        XCTAssertEqual(f.match, "exact")
        XCTAssertGreaterThan(f.cover?.count ?? 0, 1000, "cover")
        XCTAssertGreaterThan(f.shot?.count ?? 0, 1000, "screenshot")
        XCTAssertTrue(f.manualURL?.hasSuffix(".pdf") == true, f.manualURL ?? "no manual")
    }
}
