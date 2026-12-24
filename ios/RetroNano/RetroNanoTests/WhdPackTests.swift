import XCTest
@testable import RetroNano

/// Adding a WHDLoad game from a pack, as tools/whdpack.py (Android's WhdPackTest). The live grandis test runs with
/// GRANDIS_LIVE=1 in the scheme's environment (it uses the network).
@MainActor
final class WhdPackTests: XCTestCase {
    func testPackageNames() {
        XCTAssertEqual(WhdPack.packageName("Xenon2_v1.13_2Disk_0297.lha"), "Xenon2")
        XCTAssertEqual(WhdPack.packageName("/x/Xenon_v1.2_0399.LHA"), "Xenon")
    }

    func testPicoCommand() {
        XCTAssertEqual(WhdPack.picoCommand("DH1:X/Xenon", "Xenon.slave", ["PRELOAD", "CUSTOM1=a b"]),
                       "whd \"DH1:X/Xenon\" \"Xenon.slave\" PRELOAD \"CUSTOM1=a b\"")
    }

    func testIconArgs() {
        XCTAssertEqual(AmigaIcon.whdloadArgs(["SLAVE=a.slave", "PRELOAD", "(NOVBRMOVE)", ";comment", "IM1=xyz",
                                              "PRELOADSIZE=8000", "CUSTOM1=1 2", "*** DON'T EDIT THE FOLLOWING LINES ***"]),
                       ["PRELOAD", "CUSTOM1=\"1 2\""])
    }

    func testResultFromFloppy() throws {
        let running = try Ofs.make(volume: "WHDLAUNCH", files: [("launch", Array("x".utf8)), ("reports", Array("r".utf8))])
        XCTAssertNil(WhdPack.result(running).0)
        let ok = try Ofs.make(volume: "WHDLAUNCH", files: [("reports", Array("r".utf8)), ("done", Array("OK\n".utf8))])
        XCTAssertEqual(WhdPack.result(ok).0, true)
        XCTAssertEqual(WhdPack.result(ok).1, "")
        let bad = try Ofs.make(volume: "WHDLAUNCH", files: [("done", Array("FAILED some files differ after unpacking\n".utf8)),
                                                            ("check.log", Array("Games:X/Xenon/a: bad\n".utf8))])
        XCTAssertEqual(WhdPack.result(bad).0, false)
        XCTAssertEqual(WhdPack.result(bad).1, "some files differ after unpacking\nGames:X/Xenon/a: bad\n")
    }

    private var dir: URL { Bundle(for: WhdPackTests.self).url(forResource: "whdcheck", withExtension: nil)! }

    /// The shared installs get the same verdict as tools/whdpack.py read(): most are whdload.de installs, not packs.
    func testReadVerdictsAsPython() throws {
        let python = ["Glubble": "no WHDLoad icon", "KarateKid2": "no WHDLoad icon", "KirosQuest": "no WHDLoad icon",
                      "LastNinja2": "ok", "LionKing": "a pack should hold one drawer, this one has 0: none",
                      "Llamatron": "no WHDLoad icon", "Menace": "no WHDLoad icon", "TinyInvaders": "no WHDLoad icon",
                      "VikingChild": "no WHDLoad icon"]
        for (name, want) in python {
            let data = [UInt8](try Data(contentsOf: dir.appendingPathComponent("\(name).lha")))
            do {
                _ = try WhdPack.read(data, filename: "\(name).lha")
                XCTAssertEqual("ok", want, name)
            } catch {
                XCTAssertTrue("\(error)".hasPrefix(want), "\(name): \(error)")
            }
        }
    }

    /// LastNinja2 as a pack: the whd block, files.crc and the install script are tools/whdpack.py's
    /// (whdpack-lastninja2.json, made by it); the floppy holds the script, both tools and the CRC list.
    func testLastNinja2AsPython() throws {
        let data = [UInt8](try Data(contentsOf: dir.appendingPathComponent("LastNinja2.lha")))
        let want = try JSONValue.parse(String(decoding: try Data(contentsOf: Bundle(for: WhdPackTests.self)
            .url(forResource: "whdpack-lastninja2", withExtension: "json")!), as: UTF8.self))
        let p = try WhdPack.read(data, filename: "LastNinja2_v1.0_0001.lha")
        XCTAssertEqual(WhdPack.whdBlock(p, letter: "L").compact, want["block"]!.compact)
        XCTAssertEqual(latin1(WhdPack.crcList(p, letter: "L")), want["crc"]!.string)
        // the script: the same lines but its first (who made it)
        let py = want["script"]!.string!.components(separatedBy: "\n").dropFirst()
        let sw = latin1(WhdPack.script(p, letter: "L", title: "Last Ninja 2")).components(separatedBy: "\n").dropFirst()
        XCTAssertEqual(Array(sw), Array(py))
        let adf = try WhdPack.disk(p, letter: "L", title: "Last Ninja 2", crcTool: [1, 2, 3], lhaTool: [4, 5])
        XCTAssertEqual(Ofs.readFile(adf, "crc"), [1, 2, 3])
        XCTAssertEqual(Ofs.readFile(adf, "lha"), [4, 5])
        XCTAssertEqual(Ofs.readFile(adf, "files.crc"), WhdPack.crcList(p, letter: "L"))
        XCTAssertNil(WhdPack.result(adf).0)                   // not done yet
        XCTAssertNotNil(Bundle.main.url(forResource: "crc", withExtension: nil), "the app carries the crc tool")
    }

    /// Searches and fetches on ftp.grandis.nu for real: the FTP client's LIST, CWD and passive mode.
    func testGrandisLive() async throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["GRANDIS_LIVE"] == "1", "set GRANDIS_LIVE=1 to search grandis")
        let found = try await WhdPack.grandisFind("xenon")
        XCTAssertTrue(found.contains { $0.name == "Xenon_v1.2_0399.lha" && $0.size == 218472 }, "\(found)")
        let f = found.first { $0.name == "Xenon_v1.2_0399.lha" }!
        let p = try WhdPack.read(try await WhdPack.grandisGet(f.path), filename: f.name)
        XCTAssertEqual(p.drawer, "Xenon")
        let digits = try await WhdPack.grandisFind("1000cc")    // the titles that start with a digit: folder "0"
        XCTAssertTrue(!digits.isEmpty && digits.allSatisfy { $0.path.contains("/0/") }, "\(digits)")
    }
}
