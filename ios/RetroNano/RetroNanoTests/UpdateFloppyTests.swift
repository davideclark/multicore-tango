import XCTest
@testable import RetroNano

final class UpdateFloppyTests: XCTestCase {
    /// As tools/whdupdate.py amiga_hash(): each name on the update floppy's root has its own slot.
    func testHashSlots() {
        XCTAssertEqual(UpdateFloppy.hashSlot("launch"), 33)
        XCTAssertEqual(UpdateFloppy.hashSlot("new"), 61)
        XCTAssertEqual(UpdateFloppy.hashSlot("done"), 10)
        XCTAssertEqual(UpdateFloppy.hashSlot("reports"), 42)
    }

    private func root(_ names: [String]) -> Data {
        var b = Data(count: 512)
        b[3] = 2            // T_HEADER
        b[511] = 1          // ST_ROOT
        for n in names { b[24 + 4 * UpdateFloppy.hashSlot(n) + 3] = 0x70 }   // a block number
        return b
    }

    func testStates() {
        XCTAssertEqual(UpdateFloppy.state(rootBlock: root(["launch", "new", "reports"])), .notDone)
        XCTAssertEqual(UpdateFloppy.state(rootBlock: root(["launch", "new", "reports", "done"])), .done)
        XCTAssertEqual(UpdateFloppy.state(rootBlock: root(["launch", "new"])), .unknown, "an older floppy")
        XCTAssertEqual(UpdateFloppy.state(rootBlock: Data(count: 512)), .unknown, "not a root block")
        XCTAssertEqual(UpdateFloppy.state(rootBlock: Data(count: 100)), .unknown)
        // a slice not starting at 0 (as Data.prefix of a bigger buffer may be)
        var big = Data(count: 600); big.replaceSubrange(88..<600, with: root(["reports", "done"]))
        XCTAssertEqual(UpdateFloppy.state(rootBlock: big[88..<600]), .done)
    }

    /// A floppy made by tools/whdupdate.py: UPDATE_ADF=<file> UPDATE_EXPECT=done|notDone|unknown.
    func testRealFloppy() throws {
        let env = ProcessInfo.processInfo.environment
        guard let path = env["UPDATE_ADF"], let expect = env["UPDATE_EXPECT"] else { throw XCTSkip("UPDATE_ADF not set") }
        let d = try Data(contentsOf: URL(fileURLWithPath: path))
        let s = UpdateFloppy.state(rootBlock: d[880 * 512..<881 * 512])
        XCTAssertEqual("\(s)", expect)
    }
}
