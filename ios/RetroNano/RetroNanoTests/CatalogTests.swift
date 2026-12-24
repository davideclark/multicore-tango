import XCTest
@testable import RetroNano

final class CatalogTests: XCTestCase {
    private struct File: Decodable { var titles: [CatalogTitle] }

    func testGameDecodesAndPlays() throws {
        let json = #"{"titles":[{"key":"0/1 Across 2 Down","title":"1 Across 2 Down","entry":0,"section":"games","folder":"0","lang":"en","aga":false,"disks":[{"label":"1","path":"Games/0/1 Across 2 Down_Disk1.adf"},{"label":"2","path":"Games/0/1 Across 2 Down_Disk2.adf"}],"profile":"A500","year":1991}]}"#
        let t = try JSONDecoder().decode(File.self, from: Data(json.utf8)).titles[0]
        XCTAssertEqual(t.id, "games/0/1 Across 2 Down")
        XCTAssertEqual(t.year, "1991")
        let p = t.playTitle()
        XCTAssertEqual(p.disks, ["Games/0/1 Across 2 Down_Disk1.adf", "Games/0/1 Across 2 Down_Disk2.adf"])
        XCTAssertEqual(p.entry, 0)
        XCTAssertEqual(p.profileName(override: nil), "A500")
    }

    func testWorkbenchHddAsOneOrMany() throws {
        let json = #"{"titles":[{"key":"WB","title":"Workbench 3.1 HD","section":"workbench","entry":7,"profile":"A1200","kickstart":"3.1","system":true,"hdd":"HDD/system.hdf"},{"key":"Net","title":"Workbench 3.1 Networking","section":"workbench","entry":8,"profile":"A1200","system":true,"hdd":["HDD/system.hdf","HDD/games.hdf"]}]}"#
        let ts = try JSONDecoder().decode(File.self, from: Data(json.utf8)).titles
        XCTAssertEqual(ts[0].hdd, ["HDD/system.hdf"])
        XCTAssertEqual(ts[1].hdd, ["HDD/system.hdf", "HDD/games.hdf"])
        XCTAssertTrue(ts[0].isWorkbench)
        XCTAssertEqual(ts[0].subtitle, "A1200 · Kickstart 3.1")
        let plan = try PlayPlan.make(ts[1].playTitle(), current: Steps.parseOptions([FakeShell.opts]), machines: testMachines)
        XCTAssertTrue(plan.whileHeld.contains("mount 4 HDD/system.hdf") && plan.whileHeld.contains("mount 5 HDD/games.hdf"))
    }
}
