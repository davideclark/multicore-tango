import XCTest
import zlib
@testable import RetroNano

/// The quick check's pieces against tests/whdcheck (made by tools/make_whdcheck_tests.py from the Python reference;
/// in the test bundle as the folder "whdcheck"). As Android's WhdCheckTest.
@MainActor
final class WhdCheckTests: XCTestCase {
    private var dir: URL { Bundle(for: WhdCheckTests.self).url(forResource: "whdcheck", withExtension: nil)! }
    private func bytes(_ name: String) throws -> [UInt8] { [UInt8](try Data(contentsOf: dir.appendingPathComponent(name))) }
    private func expected() throws -> JSONValue {
        try JSONValue.parse(String(decoding: try Data(contentsOf: dir.appendingPathComponent("expected.json")), as: UTF8.self))
    }

    func testLhaInstallsUnpackAsThePythonReader() throws {
        for (name, e) in try expected()["installs"]!.members! {
            let data = try bytes("\(name).lha")
            let entries = try Lha.entries(data)
            let want = e["entries"]!.array!
            XCTAssertEqual(entries.count, want.count, name)
            for (i, o) in want.enumerated() {
                XCTAssertEqual(entries[i].path, o["path"]!.string)
                XCTAssertEqual(entries[i].method, o["method"]!.string)
                XCTAssertEqual(entries[i].size, o["size"]!.int)
                XCTAssertEqual(entries[i].crc, o["crc"]!.int)
            }
            let files = try Lha.unpack(data)
            let wantFiles = e["files"]!.members!
            XCTAssertEqual(Set(files.map(\.0)), Set(wantFiles.map(\.0)), name)
            for (p, f) in wantFiles {
                XCTAssertEqual(WhdCheck.sha256(files.first { $0.0 == p }!.1), f["sha256"]!.string, "\(name) \(p)")
            }
            let slaves = WhdCheck.slavesOf(files)
            for (s, si) in e["slaves"]!.members! {
                let sl = slaves.first { $0.0 == s.lowercased() }!.1
                let info = try WhdCheck.slaveInfo(sl.1)
                XCTAssertEqual(WhdCheck.release(info), si["release"]!.string)
                XCTAssertEqual(info.currentDir, si["current_dir"]!.string)
                XCTAssertEqual(sl.2 != nil, si["readme"]!.bool)
            }
        }
    }

    private func gunzip(_ d: [UInt8]) throws -> [UInt8] {
        var s = z_stream()
        XCTAssertEqual(inflateInit2_(&s, 47, ZLIB_VERSION, Int32(MemoryLayout<z_stream>.size)), Z_OK)
        defer { inflateEnd(&s) }
        var input = d
        var out = [UInt8]()
        var buf = [UInt8](repeating: 0, count: 1 << 16)
        var rc: Int32 = Z_OK
        input.withUnsafeMutableBufferPointer { inp in
            s.next_in = inp.baseAddress
            s.avail_in = uInt(inp.count)
            repeat {
                buf.withUnsafeMutableBufferPointer { b in
                    s.next_out = b.baseAddress
                    s.avail_out = uInt(b.count)
                    rc = inflate(&s, Z_NO_FLUSH)
                    out += b[0..<(b.count - Int(s.avail_out))]
                }
            } while rc == Z_OK
        }
        XCTAssertEqual(rc, Z_STREAM_END)
        return out
    }

    func testOfsFloppyIsByteForByteThePythonOne() throws {
        let big = (0..<40000).map { i in UInt8((i * 7 + i / 255) & 0xFF) }
        var files: [(String, [UInt8])] = [
            ("launch", Array("Echo hi\n".utf8)), ("reports", Array("r\n".utf8)),
            ("new/Game.Slave", (0..<(256 * 5)).map { UInt8($0 % 256) }), ("new/ReadMe", [UInt8](repeating: UInt8(ascii: "x"), count: 600)),
            ("big", big), ("a/b/deep", Array("deep".utf8)),
        ]
        for i in 0..<80 { files.append(("many/f\(i)", [UInt8](repeating: UInt8(i), count: i * 37))) }
        let adf = try Ofs.make(volume: "WHDLAUNCH", files: files)
        let want = try gunzip(try bytes("ofs.adf.gz"))
        XCTAssertEqual(adf.count, want.count)
        let first = adf.indices.first { adf[$0] != want[$0] }
        XCTAssertNil(first, "first differing byte (block \(first.map { $0 / 512 } ?? -1))")
        let ofs = try expected()["ofs"]!
        XCTAssertEqual(WhdCheck.sha256(adf), ofs["sha256"]!.string)
        for (n, h) in ofs["hash"]!.members! { XCTAssertEqual(Ofs.nameHash(n), h.int, n) }
        // the file reader finds a root file again
        XCTAssertEqual(Ofs.readFile(adf, "launch"), Array("Echo hi\n".utf8))
        XCTAssertEqual(Ofs.readFile(adf, "BIG"), big)
        XCTAssertNil(Ofs.readFile(adf, "none"))
    }

    func testChangeListReadAsThePythonCheck() throws {
        let c = WhdCheck.changes(Data(try bytes("new500.html")))
        let e = try expected()["changes"]!
        XCTAssertEqual(c.lines.count, e["count"]!.int)
        XCTAssertEqual([c.lines.first!.0, c.lines.first!.1], e["first"]!.array!.map { $0.string! })
        XCTAssertEqual([c.lines.last!.0, c.lines.last!.1], e["last"]!.array!.map { $0.string! })
        XCTAssertEqual(c.oldest, e["oldest"]!.string)
    }

    func testMenaceOfferAndFloppyAsThePythonCheck() throws {
        let o = try expected()["offer"]!
        let files = try Lha.unpack(try bytes(o["install"]!.string!))
        let ups = try WhdCheck.offer(o["record"]!, files)
        let want = o["updates"]!.array!
        XCTAssertEqual(ups.count, want.count)
        for (i, x) in want.enumerated() {
            XCTAssertEqual(ups[i].slave, x["slave"]!.string)
            XCTAssertEqual(ups[i].from, x["from"]!.string)
            XCTAssertEqual(ups[i].to, x["to"]!.string)
            XCTAssertEqual(ups[i].ok, x["ok"]!.bool)
            XCTAssertEqual(ups[i].why, x["why"]!.string)
            XCTAssertEqual(ups[i].sha256, x["sha256"]!.string)
        }
        let ok = ups.filter(\.ok)
        let start = ("Menace.Slave", ["PRELOAD"])
        XCTAssertEqual(latin1(WhdCheck.script("M/Menace", ok, start: start)), o["script"]!.string)
        XCTAssertEqual(WhdCheck.sha256(try WhdCheck.disk("M/Menace", ok, start: start)), o["floppy_sha256"]!.string)
    }

    func testPlanFindsMenaceOnlyWhenItChangedSinceTheCheck() async throws {
        let e = try expected()
        let rec = WhdCheck.Rec(section: "games", letter: "M", entry: 1339, rev: 1, record: e["offer"]!["record"]!)
        let page = Data(try bytes("new500.html"))
        let menace = Data(try bytes("Menace.lha"))
        let (checked, offers) = try await WhdCheck.plan([rec], checked: "2023-07-06", page: page) { url in
            XCTAssertTrue(url.hasSuffix("/Menace.lha"), url)
            return menace
        }
        XCTAssertEqual(checked, e["changes"]!["first"]!.array![0].string)
        let inList = WhdCheck.changes(page).lines.contains { $0.1 == "Menace" }
        XCTAssertEqual(offers.count, inList ? 1 : 0)
        if let first = offers.first {
            XCTAssertEqual(first.newRecord["whd"]?["update"]?["adf"]?.string, "Launcher/whdupdate/games-1339.adf")
        }
    }

    func testReleaseOrder() {
        XCTAssertEqual(WhdCheck.newer("Version 1.2 (28 Jun 2006)", "Version 1.3 (23 Jan 2024)"), true)
        XCTAssertEqual(WhdCheck.newer("Version 1.5a (05.06.2017)", "Version 1.5 (01.01.2020)"), false)
        XCTAssertEqual(WhdCheck.newer("Version 1.5 (01.01.2017)", "Version 1.5 (01.01.2020)"), true)
        XCTAssertEqual(WhdCheck.newer("Version 3.0 (09-oct-04  21:42:36)", "Version 3.0 (18-may-20  10:21:22)"), true)
        XCTAssertNil(WhdCheck.newer("", ""))
        XCTAssertEqual(WhdCheck.newer("", "Version 1.0"), true)
    }
}
