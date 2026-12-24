import XCTest
@testable import RetroNano

/// Adding a disk: the rules against the web launcher's (tools/make_disk_cases.py), the order with a pretended card (Android's
/// AcornDiskTest).
@MainActor
final class AcornDiskTests: XCTestCase {
    private var data: URL {
        URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("../../../launcher/data/acorn").standardized
    }

    /// disk_cases.bin: the cases' disks one after another, cut out of the collection. Copyrighted: only on a computer that has them.
    func testRealDisksAsTheWebLauncher() throws {
        guard let img = try? FileHandle(forReadingFrom: data.appendingPathComponent("disk_cases.bin")) else { throw XCTSkip("no real disks here") }
        let o = try JSONValue.parse(String(contentsOf: data.appendingPathComponent("disk_cases.json"), encoding: .utf8))
        var texts = 0
        let cases = try XCTUnwrap(o["disks"]?.array)
        for c in cases {
            let n = try XCTUnwrap(c["n"]?.int), name = try XCTUnwrap(c["name"]?.string)
            let bytes = [UInt8](try XCTUnwrap(img.read(upToCount: AcornDisk.disk)))
            let s = AcornDisk.Side(n, name, bytes, first: c["first"]?.int, second: c["second"]?.int)
            XCTAssertTrue(AcornChanges.same(c["fields"], .object(AcornDisk.fields(s))), "disk \(n): \(JSONValue.object(AcornDisk.fields(s)).compact.prefix(300))")
            XCTAssertEqual(AcornDisk.instructions([s], name), c["text"]?.string, "disk \(n)'s text")
            if c["text"]?.string?.isEmpty == false { texts += 1 }
        }
        print("compared \(cases.count) disks, \(texts) with instructions")
        XCTAssertGreaterThan(texts, 5)
    }

    // MARK: - A pretended card

    private final class Ram: Mmb {
        var b = [UInt8](repeating: 0, count: 2 * AcornDisk.part)
        var writes = 0
        var cutAt = 0
        var size: Int { b.count }
        init() { for p in 0...1 { for i in 0..<511 { b[p * AcornDisk.part + 16 + 16 * i + 15] = 0xF0 } } }
        func read(_ at: Int, _ n: Int) async throws -> [UInt8] { Array(b[at..<at + n]) }
        func write(_ at: Int, _ data: [UInt8]) async throws {
            writes += 1
            if writes == cutAt { throw DiskProblem(description: "cut off") }
            b.replaceSubrange(at..<at + data.count, with: data)
        }
    }

    private final class Cards: DiskTitles {
        var recs = [String: JSONValue]()
        var onPut: ((JSONValue) -> Void)?
        var refuseTitles = false
        func sync() async {}
        func taken() -> Set<Int> { Set(recs.keys.filter { $0.hasPrefix("disks/") }.compactMap { Int($0.dropFirst(6)) }) }
        func disk(_ n: Int) -> JSONValue? { recs["disks/\(n)"] }
        func put(_ rec: JSONValue) async throws {
            if let f = onPut { onPut = nil; f(rec) }
            let id = "\(rec["section"]!.string!)/\(rec["entry"]!.int!)"
            if refuseTitles, !id.hasPrefix("disks") { throw DiskProblem(description: "cut off") }
            if rec["adding"] != nil, recs[id] != nil { throw TitleListWriter.Changed() }
            recs[id] = rec
        }
        func remove(_ section: String, _ n: Int) async throws { recs["\(section)/\(n)"] = nil }
        func newEntry(_ section: String) async throws -> Int { 5000 }
        var unfinished: [[Int]] {
            AcornDiskAdder.unfinished(Dictionary(uniqueKeysWithValues: recs.filter { $0.value["adding"] != nil }.map { (Int($0.key.split(separator: "/")[1])!, $0.value) }))
        }
    }

    private let side: [UInt8] = {
        var s = [UInt8](repeating: 0, count: AcornDisk.disk)
        func put(_ b: [UInt8], _ at: Int) { s.replaceSubrange(at..<at + b.count, with: b) }
        put(Array("MYDISK  ".utf8), 0); s[0x105] = 8; s[0x106] = 0x33; s[0x107] = 0x20
        put(Array("!BOOT  $".utf8), 8); put([0, 0, 0, 0, 5, 0, 0, 2], 0x108); put(Array("RUN\r\n".utf8), 512)
        return s
    }()
    private func adder(_ l: Cards, _ m: Ram) -> AcornDiskAdder { AcornDiskAdder(list: l, mmb: m) { _ in } }

    func testOneSide() async throws {
        let m = Ram(), l = Cards()
        try await m.write(AcornDisk.entryAt(1), AcornDisk.entry("USED"))
        let id = try await adder(l, m).add("x.ssd", side, electron: false, name: nil, today: "2026-12-24")
        XCTAssertEqual(id, "beeb/5000")
        let t = try XCTUnwrap(l.recs[id])
        XCTAssertEqual(t["title"]?.string, "MYDISK"); XCTAssertEqual(t["disk"]?.int, 2)
        XCTAssertEqual(t["start"]?.compact, #"{"type":["OS.\"DIN 0 2\""],"shift":true}"#)
        XCTAssertNil(l.recs["disks/2"]?["adding"])
        XCTAssertEqual(Array(m.b[AcornDisk.diskAt(2)..<AcornDisk.diskAt(3)]), side)
        XCTAssertEqual(Array(m.b[AcornDisk.entryAt(1)..<AcornDisk.entryAt(1) + 4]), Array("USED".utf8))
        let there = try await AcornDisk.isThere(m, 2)
        XCTAssertTrue(there)
        _ = try await adder(l, m).add("x.ssd", side, electron: true, name: "Elk", today: "2026-12-24")
        XCTAssertEqual(l.recs["disks/511"]?["profile"]?.string, "electron")
    }

    func testTwoSides() async throws {
        var both = [UInt8]()
        for t in 0..<80 { for _ in 0...1 { both += side[t * 2560..<(t + 1) * 2560] } }
        let m = Ram(), l = Cards()
        let id = try await adder(l, m).add("x.dsd", both, electron: false, name: "Two", today: "2026-12-24")
        let t = try XCTUnwrap(l.recs[id])
        XCTAssertEqual(t["title"]?.string, "Two"); XCTAssertEqual(t["disk"]?.int, 20)
        XCTAssertEqual(l.recs["disks/20"]?["second"]?.int, 21); XCTAssertEqual(l.recs["disks/21"]?["first"]?.int, 20)
        XCTAssertEqual(Array(m.b[AcornDisk.diskAt(21)..<AcornDisk.diskAt(22)]), side)
    }

    func testRefused() async {
        let m = Ram(), l = Cards()
        for (n, d) in [("x.ssd", side + [1]), ("x.adf", side), ("x.ssd", [UInt8](repeating: 0, count: 1000))] {
            do { _ = try await adder(l, m).add(n, d, electron: false, name: nil, today: ""); XCTFail(n) }
            catch { XCTAssertTrue(error is DiskProblem) }
        }
        XCTAssertEqual(m.writes, 0); XCTAssertTrue(l.recs.isEmpty)
    }

    func testBothTakeTheSameSlot() async throws {
        let m = Ram(), l = Cards()
        l.onPut = { rec in l.recs["disks/\(rec["entry"]!.int!)"] = rec.setting("title", .string("Other")) }
        let id = try await adder(l, m).add("x.ssd", side, electron: false, name: "Mine", today: "")
        XCTAssertEqual(l.recs["disks/1"]?["title"]?.string, "Other")
        XCTAssertEqual(l.recs[id]?["disk"]?.int, 2)
    }

    func testCutOff() async throws {
        let m = Ram(), l = Cards()
        m.cutAt = 1
        _ = try? await adder(l, m).add("x.ssd", side, electron: false, name: nil, today: "")
        XCTAssertEqual(l.unfinished, [[1]])
        let gone = try await adder(l, m).finish([1])
        XCTAssertNil(gone); XCTAssertTrue(l.recs.isEmpty)
        m.cutAt = 0
        l.refuseTitles = true
        _ = try? await adder(l, m).add("x.ssd", side, electron: false, name: nil, today: "")
        l.refuseTitles = false
        let id = try await adder(l, m).finish(try XCTUnwrap(l.unfinished.first))
        XCTAssertEqual(l.recs[try XCTUnwrap(id)]?["disk"]?.int, 1); XCTAssertTrue(l.unfinished.isEmpty)
    }

    func testPictureRecord() {
        XCTAssertEqual(AcornEditor.media("media/beeb/00/7", "shot.jpg", first: true, stamp: "x").compact,
            #"{"shot":"media/beeb/00/7/shot.jpg","phone_files":["shot-phone.jpg"],"screen":["shot-s.jpg","shot-l.jpg","icon-s.565","icon-l.565"],"first":true,"stamp":"x"}"#)
        let none = AcornEditor.media("d", nil, first: true, stamp: "x")
        XCTAssertEqual(none.compact, #"{"none":true,"first":true,"stamp":"x"}"#)
        XCTAssertTrue(AcornEditor.hasOriginal(.object([("media", none)])))
    }
}
