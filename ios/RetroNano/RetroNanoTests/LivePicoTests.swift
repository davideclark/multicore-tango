import XCTest
@testable import RetroNano

/// Against a real Pico, only when PICO_HOST is set (xcodebuild: TEST_RUNNER_PICO_HOST=<ip>). Read-only (FTP RETR)
/// except testFTPStoreLive, which also needs FTP_STORE=1.
@MainActor
final class LivePicoTests: XCTestCase {
    /// The title list sync against a real Pico for up to LIBRARY_SECONDS (default 90), printing its log. Read-only.
    func testLibrarySyncLive() async throws {
        guard let host = ProcessInfo.processInfo.environment["PICO_HOST"] else { throw XCTSkip("PICO_HOST not set") }
        let secs = Double(ProcessInfo.processInfo.environment["LIBRARY_SECONDS"] ?? "90") ?? 90
        let sync = LibrarySync(systemID: UUID())
        defer { sync.clearCopy() }
        let t0 = Date()
        let run = Task { await sync.sync(host: host) }
        var last = ""
        while Date().timeIntervalSince(t0) < secs {
            let h = "\(sync.headline) | \(sync.current ?? "-") | \(sync.bytesDone)"
            if h != last { print("LIVE \(Int(Date().timeIntervalSince(t0)))s \(h)"); last = h }
            if !sync.isActive && Date().timeIntervalSince(t0) > 2 { break }
            try await Task.sleep(for: .milliseconds(250))
        }
        sync.stop()
        await run.value
        for l in sync.log { print("LIVE log: \(l)") }
    }

    /// Writes an 880K file to the card's `Launcher/library/incoming/` by FTP (as Add copies a disk), checks its
    /// size, deletes it. Only with FTP_STORE=1 as well (it writes to the card).
    func testFTPStoreLive() async throws {
        guard let host = ProcessInfo.processInfo.environment["PICO_HOST"] else { throw XCTSkip("PICO_HOST not set") }
        guard ProcessInfo.processInfo.environment["FTP_STORE"] == "1" else { throw XCTSkip("FTP_STORE not set") }
        let body = Data((0..<901_120).map { UInt8(truncatingIfNeeded: $0 &* 7) })
        let path = "/Launcher/library/incoming/phonetest.tmp"
        let ftp = FTPClient(host: host)
        try await ftp.connect()
        defer { ftp.close() }
        let t0 = Date()
        var last = 0
        try await ftp.store(path, body) { n in
            if n - last >= 128 * 1024 || n == body.count { print("LIVE \(n / 1024) KB at \(FTPClient.secs(Date(), t0))"); last = n }
        }
        print("LIVE stored in \(FTPClient.secs(Date(), t0))")
        let size = try await ftp.size(path)
        _ = try await ftp.delete(path)
        XCTAssertEqual(size, body.count)
    }

    /// The update floppy's root block by FTP (a 512-byte read with REST); today's card floppies are older: unknown.
    func testUpdateFloppyLive() async throws {
        guard let host = ProcessInfo.processInfo.environment["PICO_HOST"] else { throw XCTSkip("PICO_HOST not set") }
        let adf = ProcessInfo.processInfo.environment["UPDATE_CARD_ADF"] ?? "Launcher/whdupdate/games-2515.adf"
        let t = Date()
        let s = await UpdateFloppy.check(host: host, adf: adf)
        print("LIVE update floppy \(adf): \(s) in \(Int(Date().timeIntervalSince(t) * 1000)) ms")
        XCTAssertEqual("\(s)", ProcessInfo.processInfo.environment["UPDATE_EXPECT"] ?? "unknown")
        let ftp = FTPClient(host: host)
        try await ftp.connect()
        let b = try await ftp.retrieveRange(adf, offset: 880 * 512, count: 512)
        XCTAssertEqual(b.count, 512)
        let size = try await ftp.size(adf)
        XCTAssertEqual(size, 901_120, "the control connection still works after the cut")
        ftp.close()
    }
}
