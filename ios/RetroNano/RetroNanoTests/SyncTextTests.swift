import XCTest
@testable import RetroNano

final class SyncTextTests: XCTestCase {
    func testTimeLeft() {
        XCTAssertNil(SyncText.left(elapsed: 4, done: 10, rest: 10), "too early")
        XCTAssertNil(SyncText.left(elapsed: 10, done: 0, rest: 10), "nothing done")
        XCTAssertEqual(SyncText.left(elapsed: 10, done: 5, rest: 20), 40)
    }
}
