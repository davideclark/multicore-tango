import UIKit
import XCTest
@testable import RetroNano

final class PicturePackTests: XCTestCase {
    private func pack(_ files: [(String, Data)]) -> Data {
        var index = [String: [Int]](), offset = 0
        for (n, d) in files { index[n] = [offset, d.count]; offset += d.count }
        let head = try! JSONSerialization.data(withJSONObject: ["files": index], options: [.sortedKeys])
        var out = Data("RNPACK1\n".utf8)
        withUnsafeBytes(of: UInt32(head.count).bigEndian) { out.append(contentsOf: $0) }
        out.append(head)
        for (_, d) in files { out.append(d) }
        return out
    }

    func testReadIndex() throws {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("t.pack")
        try pack([("media/games/1/cover.jpg", Data("AAAA".utf8)), ("media/games/2/shot.jpg", Data("BBBBBB".utf8))]).write(to: url)
        let idx = try PicturePack.readIndex(url)
        let b = try XCTUnwrap(idx.files["media/games/2/shot.jpg"])
        let h = try FileHandle(forReadingFrom: url)
        try h.seek(toOffset: idx.dataStart + b.offset)
        XCTAssertEqual(try h.read(upToCount: b.size), Data("BBBBBB".utf8))
        try h.close()
    }

    func testNotAPack() throws {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("x.pack")
        try Data("hello, world".utf8).write(to: url)
        XCTAssertThrowsError(try PicturePack.readIndex(url))
    }

    /// A bundle from the card (`Launcher/library/packs/<section>/<L>.pack`: made by the retired tools/build_phone_data.py,
    /// in git history, and copied into the list by tools/make_library.py; PACK_FILE=<path>): every picture decodes.
    func testPythonBuiltPack() throws {
        guard let path = ProcessInfo.processInfo.environment["PACK_FILE"] else { throw XCTSkip("PACK_FILE not set") }
        let url = URL(fileURLWithPath: path)
        let idx = try PicturePack.readIndex(url)
        let h = try FileHandle(forReadingFrom: url)
        defer { try? h.close() }
        for (name, e) in idx.files {
            try h.seek(toOffset: idx.dataStart + e.offset)
            let d = try XCTUnwrap(try h.read(upToCount: e.size))
            XCTAssertNotNil(UIImage(data: d), name)
        }
        print("PACK_FILE: \(idx.files.count) pictures decode")
        XCTAssertGreaterThan(idx.files.count, 0)
    }
}
