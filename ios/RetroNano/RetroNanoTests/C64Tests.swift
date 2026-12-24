import XCTest
@testable import RetroNano

/// The C64's rules as the web launcher has them (c64_cases.json: tools/make_c64_cases.py), and changing a pretended card
/// (Android's C64Test).
@MainActor
final class C64Tests: XCTestCase {
    private var cases: JSONValue!
    override func setUp() async throws {
        let url = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "c64_cases", withExtension: "json"))
        cases = try JSONValue.parse(String(contentsOf: url, encoding: .utf8))
    }
    private func rows(_ k: String) throws -> [[String]] { try XCTUnwrap(cases[k]?.array).map { $0.array!.compactMap(\.string) } }

    private final class Ram: CardFiles {
        var f: [String: Data]
        var flip = 0
        init(_ f: [String: Data] = [:]) { self.f = f }
        func names(_ folder: String) -> Set<String> {
            Set(f.keys.filter { $0.hasPrefix(folder + "/") && !$0.dropFirst(folder.count + 1).contains("/") }.map { String($0.dropFirst(folder.count + 1)) })
        }
        func list(_ folder: String) async throws -> [String] { Array(names(folder)) }
        func get(_ path: String) async throws -> Data { f[path]! }
        func put(_ path: String, _ data: Data) async throws { f[path] = flip > 0 ? data.dropLast() : data; flip -= 1 }
        func rename(_ from: String, _ to: String) async throws -> Bool {
            if f.keys.contains(where: { $0.lowercased() == to.lowercased() }) { return false }
            guard let d = f.removeValue(forKey: from) else { return false }
            f[to] = d
            return true
        }
        func delete(_ path: String) async throws -> Bool { f.removeValue(forKey: path) != nil }
        func mkdirs(_ path: String) async throws {}
    }
    private func editor(_ r: Ram) -> C64Editor { C64Editor(card: r) { _ in } }

    func testRulesAsTheWebLauncher() throws {
        for r in try rows("titles") { XCTAssertEqual(C64Games.title(r[0]), r[1], r[0]) }
        for r in try rows("keys") { XCTAssertEqual(C64Games.key(r[0]), r[1], r[0]) }
        XCTAssertEqual(C64Games.pictureName("Ouch! Run", Data([1, 2, 3])), cases["picture"]?.string)
        XCTAssertEqual(C64Games.typing().filter { !$0.hasPrefix("pause") }, cases["typing"]?.array?.compactMap(\.string))
        for r in try rows("wrong") {
            let h = Array(r[0])
            let d = Data(stride(from: 0, to: h.count, by: 2).map { UInt8(String(h[$0...$0 + 1]), radix: 16)! })
            XCTAssertEqual(C64Games.wrong(r[1], d), r[2])
        }
    }

    /// A zip of stored files.
    private func zip(_ files: [(String, Data)]) -> Data {
        func le(_ v: Int, _ n: Int) -> [UInt8] { (0..<n).map { UInt8(v >> (8 * $0) & 0xFF) } }
        var out = Data(), dir = Data()
        for (n, d) in files {
            let at = out.count, name = Array(n.utf8)
            let common = le(0, 2) + le(0, 2) + le(0, 4) + le(0, 4) + le(d.count, 4) + le(d.count, 4) + le(name.count, 2) + le(0, 2)
            out += Data([0x50, 0x4B, 3, 4] + le(20, 2) + common + name) + d
            dir += Data([0x50, 0x4B, 1, 2] + le(20, 2) + le(20, 2) + common + le(0, 2) + le(0, 2) + le(0, 2) + le(0, 4) + le(at, 4) + name)
        }
        return out + dir + Data([0x50, 0x4B, 5, 6] + le(0, 4) + le(files.count, 2) + le(files.count, 2) + le(dir.count, 4) + le(out.count, 4) + le(0, 2))
    }

    func testLooksIntoAFile() throws {
        let d = Data(count: 99)
        XCTAssertEqual(try C64Games.look("x.zip", zip([("a/sub_hunter.prg", d), ("readme.txt", d), ("__MACOSX/x.prg", d)])).map(\.title), ["Sub Hunter"])
        XCTAssertEqual(try C64Games.look("x.zip", zip([("big.prg", Data(count: 3 << 20))])).map(\.problem), ["too large for a C64 game"])
        XCTAssertThrowsError(try C64Games.look("x.zip", zip((0...40).map { ("\($0).prg", d) })))
        XCTAssertThrowsError(try C64Games.look("x.zip", d))
        XCTAssertThrowsError(try C64Games.look("x.txt", d))
    }

    func testGamesOfTheFolder() {
        let g = C64Games.games(["both.d64", "Both.crt", "Other.D64", "notes.txt", ".prg", "adding.tmp"], ["both.00000002.webp", "both.00000001.webp", "x.webp"])
        XCTAssertEqual(g.map(\.title), ["Both", "Other"])
        XCTAssertEqual(g[0].files, ["Both.crt", "both.d64"])
        XCTAssertEqual(g[0].picture, "both.00000002.webp")
        XCTAssertEqual(C64Games.playCommands("Both.crt"), ["mount 1 C64/Both.crt"])
        XCTAssertEqual(C64Games.playCommands("T.prg"), ["eject 1", "pause 4000", "mount 2 C64/T.prg"])
        XCTAssertEqual(C64Games.playCommands("Other.D64")[0], "mount 0 C64/Other.D64")
        XCTAssertEqual(FTPCard.files(["-rw-rw-rw- 1 user group 65616 Dec 24 12:00 Honey Bee.crt", "drwxrwxrwx 1 user group 0 Dec 24 12:00 saves"]), ["Honey Bee.crt"])
    }

    func testAddAndRemove() async throws {
        let old = Data([9])
        let r = Ram(["C64/Tool.prg": old])
        r.flip = 1
        let f = try C64Games.look("new.prg", Data(count: 99))[0]
        try await editor(r).add([(f, " My  Game ")])
        XCTAssertEqual(r.f["C64/My Game.prg"], f.data)
        for bad in ["TOOL", "", "../x", "con", "a."] {
            do { try await editor(r).add([(f, bad)]); XCTFail(bad) } catch { XCTAssertTrue(error is C64Problem) }
        }
        r.flip = 2
        do { try await editor(r).add([(f, "Broken")]); XCTFail() } catch { XCTAssertTrue(error is C64Problem) }
        XCTAssertEqual(r.names("C64"), ["Tool.prg", "My Game.prg", C64Games.part])
        XCTAssertEqual(r.f["C64/Tool.prg"], old)
        r.f["Launcher/c64/removed/tool.prg"] = Data([1])
        try await editor(r).remove(["Tool.prg"])
        XCTAssertEqual(r.f["Launcher/c64/removed/Tool (2).prg"], old)
        XCTAssertNil(r.f["C64/Tool.prg"])
    }

    func testPictures() async throws {
        let p = C64Games.pictures
        let r = Ram(["\(p)/both.00000001.webp": Data([1]), "\(p)/both.00000002.webp": Data([2]), "\(p)/both 2.00000001.webp": Data([3])])
        let five = Data([5])
        let first = try await editor(r).picture("Both", five)
        let n = try XCTUnwrap(first)
        XCTAssertEqual(r.names(p), [n, "both 2.00000001.webp"])
        let again = try await editor(r).picture("Both", five)
        XCTAssertEqual(again, n)
        XCTAssertEqual(r.f["\(p)/\(n)"], five)
        try await editor(r).picture("Both", nil)
        XCTAssertEqual(r.names(p), ["both 2.00000001.webp"])
        XCTAssertEqual(r.names(C64Games.originals), ["both.00000002.webp"])             // the first one it had, not the last
        try await editor(r).original("Both")
        XCTAssertEqual(r.names(p), ["both.00000002.webp", "both 2.00000001.webp"])
        XCTAssertEqual(r.f["\(p)/both.00000002.webp"], Data([2]))
        XCTAssertTrue(r.names(C64Games.originals).isEmpty)
        do { try await editor(r).original("Both"); XCTFail() } catch { XCTAssertTrue(error is C64Problem) }
        try await editor(r).picture("Both", five)
        try await editor(r).original("Both")                                            // and once more
        XCTAssertEqual(r.names(p), ["both.00000002.webp", "both 2.00000001.webp"])
    }

    /// A C64 screen comes back with every pixel; a large picture is made smaller.
    func testWebP() throws {
        func image(_ w: Int, _ h: Int) -> CGImage {
            var px = [UInt8]()
            for y in 0..<h { for x in 0..<w { px += [UInt8(x * 7 & 0xFF), UInt8(y * 13 & 0xFF), UInt8((x ^ y) & 0xFF), 255] } }
            return CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                           bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue), provider: CGDataProvider(data: Data(px) as CFData)!,
                           decode: nil, shouldInterpolate: false, intent: .defaultIntent)!
        }
        let small = image(320, 200)
        let d = try C64Library.webp(small)
        XCTAssertEqual(String(decoding: d.prefix(4) + d[8..<12], as: UTF8.self), "RIFFWEBP")
        XCTAssertEqual(Pictures.pixels(try Pictures.load(d)), Pictures.pixels(small))
        let big = try Pictures.load(try C64Library.webp(image(1920, 1200)))
        XCTAssertEqual([big.width, big.height], [960, 600])
    }
}
