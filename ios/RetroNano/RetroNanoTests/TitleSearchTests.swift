import XCTest
@testable import RetroNano

/// The shared title-search cases (tools/search_cases.json), the same ones the web page, screens and Android pass.
/// Read from the repo through #filePath, so it runs on the simulator (skipped where the repo cannot be seen).
final class TitleSearchTests: XCTestCase {
    private func cases() throws -> [String: Any] {
        let url = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .appendingPathComponent("../../../tools/search_cases.json").standardized
        guard let data = try? Data(contentsOf: url) else { throw XCTSkip("no \(url.path) here") }
        return try JSONSerialization.jsonObject(with: data) as! [String: Any]
    }

    func testKeys() throws {
        for c in try cases()["key"] as! [[String]] {
            XCTAssertEqual(TitleSearch.key(c[0]), c[1], "key of \"\(c[0])\"")
        }
    }

    func testMatches() throws {
        for c in try cases()["match"] as! [[Any]] {
            let t = c[0] as! String, q = c[1] as! String, want = c[2] as! Bool
            XCTAssertEqual(TitleSearch.matches(t, query: q), want, "\"\(q)\" in \"\(t)\"")
        }
    }
}
