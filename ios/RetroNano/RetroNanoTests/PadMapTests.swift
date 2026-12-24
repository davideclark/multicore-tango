import XCTest
@testable import RetroNano

final class PadMapTests: XCTestCase {
    func testParseShow() {
        let s = PadMap.parse(["padmap: games/1583 (live)", "2.cross=51", "2.triangle=up", "1.share=43", "3.cross=51", "2.bogus=51"])
        XCTAssertTrue(s.supported)
        XCTAssertTrue(s.live)
        XCTAssertEqual(s.map["2"], ["cross": "51", "triangle": "up"])
        XCTAssertEqual(s.map["1"], ["share": "43"])
        XCTAssertEqual(s.count, 3)
    }

    func testOlderFirmware() {
        XCTAssertFalse(PadMap.parse(["ERROR: unknown command (try 'help')"]).supported)
        XCTAssertFalse(PadMap.parse(["usage: padmap set|clear|load|save ..."]).supported)
    }

    func testNotLive() {
        let s = PadMap.parse(["padmap: games/9"])
        XCTAssertFalse(s.live)
        XCTAssertEqual(s.count, 0)
    }

    func testTargetsAndKeys() {
        XCTAssertEqual(PadMap.targetName("up"), "Joy ↑")
        XCTAssertEqual(PadMap.targetName("43"), "key F10")
        XCTAssertEqual(PadMap.targetName("4d"), "key Help")
        XCTAssertEqual(PadMap.targetName("62"), "key Pad 0")
        XCTAssertEqual(PadMap.targetName("61"), "key Pad 9")
        XCTAssertEqual(PadMap.targetName("04"), "key A")
        XCTAssertTrue(PadMap.isValidTarget("e3"))
        XCTAssertFalse(PadMap.isValidTarget("E3"))
        XCTAssertFalse(PadMap.isValidTarget("zz"))
        XCTAssertFalse(PadMap.isValidTarget("fire3"))
    }

    func testStickInputs() {
        let usage = ["usage: padmap [show <title> | set [<title>] <port> <input> <key hex|up|down|left|right|fire|fire2> |",
                     "clear [<title>] [<port> [<input>]] | load <title> | save <title>]",
                     "title <section>/<number> (e.g. games/17): its file; without one, the live mapping",
                     "ports 1|2; inputs up down left right lup ldown lleft lright cross circle square triangle l1 r1 l2 r2 l3 r3 share"]
        XCTAssertTrue(PadMap.hasStickInputs(usage))
        XCTAssertFalse(PadMap.hasStickInputs(usage.map { $0.replacingOccurrences(of: "lup ldown lleft lright ", with: "") }))
        XCTAssertFalse(PadMap.hasStickInputs(["ERROR: unknown command (try 'help')"]))
        let old = PadMap.inputs(stick: false), new = PadMap.inputs(stick: true)
        XCTAssertEqual(old.count, 15)
        XCTAssertEqual(old.first?.name, "Up")
        XCTAssertEqual(new.count, 19)
        XCTAssertEqual(new.prefix(8).map(\.name), ["D-pad up", "D-pad down", "D-pad left", "D-pad right",
                                                   "Stick up", "Stick down", "Stick left", "Stick right"])
        XCTAssertEqual(PadMap.parse(["padmap: games/9", "2.lleft=0f"]).map["2"], ["lleft": "0f"])
    }

    @MainActor
    func testSetAndClearCommands() async {
        let fake = FakeShell()
        let a = await PadMap.set("games/1583", port: "2", input: "triangle", target: "up", on: fake)
        let b = await PadMap.set("games/1583", port: "1", input: "share", target: nil, on: fake)
        let c = await PadMap.clearAll("games/1583", on: fake)
        let bad = await PadMap.set("games/1583", port: "3", input: "cross", target: "51", on: fake)
        XCTAssertNil(a); XCTAssertNil(b); XCTAssertNil(c)
        XCTAssertNotNil(bad, "port 3 is refused before anything is sent")
        XCTAssertEqual(fake.log, ["padmap set games/1583 2 triangle up", "padmap clear games/1583 1 share",
                                  "padmap clear games/1583"])
    }
}
