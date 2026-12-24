import XCTest
@testable import RetroNano

@MainActor
final class FavouritesTests: XCTestCase {
    private func title(_ section: String, _ entry: Int?) throws -> CatalogTitle {
        let e = entry.map { ",\"entry\":\($0)" } ?? ""
        let json = #"{"titles":[{"key":"X/x","title":"X","section":"\#(section)"\#(e)}]}"#
        struct File: Decodable { var titles: [CatalogTitle] }
        return try JSONDecoder().decode(File.self, from: Data(json.utf8)).titles[0]
    }

    /// "fav games/1583" lines, and bare ones (a first line can lose "fav" as if it were the echo); junk ignored.
    func testParse() {
        XCTAssertEqual(Favourites.parse(["fav games/1583", "games/12", "fav demos/7", "OK", "fav Games/1", "fav games/x1",
                                         "games/", "/5", "a/b/c"]),
                       ["games/1583", "games/12", "demos/7"])
    }

    func testFetchAddRemoveOnThePico() async throws {
        let id = UUID()
        defer { UserDefaults.standard.removeObject(forKey: "favourites.\(id.uuidString)") }
        let favs = Favourites(systemID: id)
        let fake = FakeShell()
        fake.favReply = ["fav games/1583"]
        await favs.fetch(on: fake)
        XCTAssertTrue(favs.loaded)
        XCTAssertTrue(favs.isFav(try title("games", 1583)))
        let menace = try title("games", 1201)
        let added = await favs.set(menace, on: true, shell: fake)
        XCTAssertNil(added)
        XCTAssertTrue(favs.isFav(menace))
        let removed = await favs.set(menace, on: false, shell: fake)
        XCTAssertNil(removed)
        XCTAssertFalse(favs.isFav(menace))
        XCTAssertEqual(fake.log, ["fav", "fav add games/1201", "fav remove games/1201"])
        // the Pico refuses: put back
        fake.failOn = "fav add"
        let refused = await favs.set(menace, on: true, shell: fake)
        XCTAssertNotNil(refused)
        XCTAssertFalse(favs.isFav(menace))
        // no entry number: nothing sent
        let none = await favs.set(try title("games", nil), on: true, shell: fake)
        XCTAssertNotNil(none)
    }

    /// An older Pico ("unknown command"): this phone's own list, kept across launches.
    func testOlderPicoKeepsALocalList() async throws {
        let id = UUID()
        defer { UserDefaults.standard.removeObject(forKey: "favourites.\(id.uuidString)") }
        let fake = FakeShell()
        fake.oldFirmware = true
        let favs = Favourites(systemID: id)
        await favs.fetch(on: fake)
        let t = try title("demos", 7)
        let r = await favs.set(t, on: true, shell: fake)
        XCTAssertNil(r)
        XCTAssertEqual(fake.log, ["fav"], "nothing more sent to a Pico without fav")
        let again = Favourites(systemID: id)
        XCTAssertTrue(again.isFav(t))
    }
}
