import XCTest
@testable import RetroNano

final class ShellReplyTests: XCTestCase {
    private func data(_ s: String) -> Data { s.data(using: .isoLatin1)! }

    func testPromptAtStartOfLine() {
        XCTAssertEqual(ShellReply.beforePrompt("> "), "")
        XCTAssertEqual(ShellReply.beforePrompt("abc\n> "), "abc")
        XCTAssertNil(ShellReply.beforePrompt("abc\n>"))
        XCTAssertNil(ShellReply.beforePrompt("a > b"))
        XCTAssertNil(ShellReply.beforePrompt(""))
    }

    /// The Pico mirrors its debug log; lines can arrive after the prompt. The reply ends at the first prompt.
    func testDebugLinesAfterPrompt() {
        let raw = data("mount 0 x.adf\r\nok\r\n> [sdc] mounting x.adf\r\n")
        let before = ShellReply.beforePrompt(raw)
        XCTAssertEqual(before, "mount 0 x.adf\nok")
        XCTAssertEqual(ShellReply.lines(before!, command: "mount 0 x.adf"), ["ok"])
    }

    /// Captured from Amiga-1 over telnet, 2026-12-01: a coloured debug line inside the echo of `name`.
    func testDebugLineInsideEcho() {
        let raw = data("n\u{1B}[0;36mUSB: JOY0: D 00 X 7d Y 80 EB 00\u{1B}[0m\r\name\r\nname: Amiga-1\r\nhost: amiga-1\r\n> ")
        let before = ShellReply.beforePrompt(raw)!
        XCTAssertEqual(ShellReply.lines(before, command: "name"), ["name: Amiga-1", "host: amiga-1"])
    }

    func testDebugLineBetweenReplyLines() {
        let raw = data("version\r\nfirmware: x\r\n\u{1B}[0;36mUSB: JOY0: D 00\u{1B}[0m\r\ncore: NanoMig\r\n> ")
        XCTAssertEqual(ShellReply.lines(ShellReply.beforePrompt(raw)!, command: "version"), ["firmware: x", "core: NanoMig"])
    }

    func testTelnetNegotiationStripped() {
        // IAC WILL ECHO, IAC WILL SUPPRESS-GO-AHEAD, then the banner
        let raw = Data([255, 251, 1, 255, 251, 3]) + data("FPGA Companion\r\n> ")
        XCTAssertEqual(ShellReply.beforePrompt(raw), "FPGA Companion")
    }

    func testDropsEcho() {
        let raw = data("name\r\nname: Amiga-1\r\nhost: amiga-1\r\n> ")
        XCTAssertEqual(ShellReply.lines(ShellReply.beforePrompt(raw)!, command: "name"),
                       ["name: Amiga-1", "host: amiga-1"])
    }

    /// Without an echo, "name: Amiga-1" starts with the command `name` but is a reply: only a whole word is an echo.
    func testReplyStartingWithCommandIsKept() {
        XCTAssertEqual(ShellReply.lines("name: Amiga-1\nhost: amiga-1", command: "name"),
                       ["name: Amiga-1", "host: amiga-1"])
    }

    /// Older firmware puts the reply on the echo's line.
    func testReplyOnEchoLine() {
        XCTAssertEqual(ShellReply.lines("version firmware: x", command: "version"), ["firmware: x"])
    }

    func testNoEcho() {
        XCTAssertEqual(ShellReply.lines("ERROR: unknown command", command: "name"), ["ERROR: unknown command"])
    }

    func testLatin1Bytes() {
        let raw = Data([0x63, 0x61, 0x66, 0xE9, 0x0D, 0x0A, 0x3E, 0x20])   // "caf\u{e9}\r\n> "
        XCTAssertEqual(ShellReply.beforePrompt(raw), "caf\u{e9}")
    }

    func testNamedFlag() {
        XCTAssertEqual(BLECentral.namedFlag(Data([0xFF, 0xFF, 0x54, 0x01])), true)
        XCTAssertEqual(BLECentral.namedFlag(Data([0xFF, 0xFF, 0x54, 0x00])), false)
        XCTAssertNil(BLECentral.namedFlag(Data([0x4C, 0x00, 0x54, 0x01])))
        XCTAssertNil(BLECentral.namedFlag(Data([0xFF, 0xFF])))
        XCTAssertNil(BLECentral.namedFlag(nil))
    }

    func testWifiStatus() {
        let st = SystemStore.parseWifiStatus(["connected: davesoffice  192.168.1.126  -45 dBm"])
        XCTAssertEqual(st?.ssid, "davesoffice")
        XCTAssertEqual(st?.ip, "192.168.1.126")
        let spaced = SystemStore.parseWifiStatus(["connected: My Home Net 10.0.0.7 -60 dBm"])
        XCTAssertEqual(spaced?.ssid, "My Home Net")
        XCTAssertEqual(spaced?.ip, "10.0.0.7")
        XCTAssertNil(SystemStore.parseWifiStatus(["not connected, trying davesoffice"]))
    }
}

final class SyncCommonTests: XCTestCase {
    func testUnsafePaths() {
        XCTAssertTrue(isSafePath("media/games/1534/cover.jpg"))
        for p in ["", "/etc/x", "../x", "a/../b", "a//b", "a\\b", "./a"] { XCTAssertFalse(isSafePath(p), p) }
    }

    func testText() {
        XCTAssertEqual(SyncText.mb(901_120), "901 KB")
        XCTAssertEqual(SyncText.mb(105_400_000), "105.4 MB")
        XCTAssertEqual(SyncText.duration(75), "1 min")
        XCTAssertEqual(SyncText.duration(42), "42 s")
    }
}
