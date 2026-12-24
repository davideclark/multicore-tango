import XCTest
@testable import RetroNano

/// Floppy drives per title and the disk plan, as web/server.py drives_why() / plan_of() / play() (Android DrivePlanTest).
@MainActor
final class DrivePlanTests: XCTestCase {
    private func title(_ disks: Int, _ extra: [(String, JSONValue)] = [], hdd: [String]? = nil,
                       profile: String? = nil) throws -> CatalogTitle {
        var m: [(String, JSONValue)] = [("title", .string("Wb")), ("folder", .string("W")), ("key", .string("W/Wb")),
                                        ("disks", .array((0..<disks).map { i in
                                            .object([("label", .string("\(i + 1)")),
                                                     ("path", .string("Games/W/Wb_Disk\(i + 1).adf"))])
                                        }))]
        if let hdd { m.append(("hdd", .array(hdd.map { .string($0) }))) }
        if let profile { m.append(("profile", .string(profile))) }
        return try CatalogTitle.fromRecord("games", "W", 3256, 1, .object(m + extra))
    }
    private let machinesD = testMachines.merging(["A500 2DF": testMachines["A500"]!.merging(["D": 1]) { $1 }]) { $1 }
    private let opts = ["T=0 Z=0 C=0 K=0 Y=0 X=1 Q=0 D=3 P=1 I=0"]

    func testCountRules() throws {
        XCTAssertEqual(DrivePlan.count(try title(3), testMachines), 3)                       // one per disk
        XCTAssertEqual(DrivePlan.count(try title(6), testMachines), 4)                       // up to 4
        XCTAssertEqual(DrivePlan.count(try title(0), testMachines), 1)
        XCTAssertEqual(DrivePlan.count(try title(0, hdd: ["HDF/a.hdf"]), testMachines), 2)   // hard disk: 2
        XCTAssertEqual(DrivePlan.count(try title(3, profile: "A500 2DF"), machinesD), 2)     // the machine's D
        let own = try title(3, [("drives", .number("1"))], profile: "A500 2DF")
        XCTAssertEqual(DrivePlan.count(own, machinesD), 1)                                   // its own wins
        XCTAssertEqual(DrivePlan.count(own, machinesD, useOwn: false), 2)
    }

    func testPlanDefaultAndSaved() throws {
        XCTAssertEqual(DrivePlan.plan(try title(3), testMachines), [.disk(0), .disk(1), .disk(2)])
        let t = try title(6, [("drives", .number("2")), ("plan", .array([.number("2"), .string("Saves")]))])
        XCTAssertEqual(DrivePlan.plan(t, testMachines), [.disk(2), .mine("Saves")])
        // a saved plan shorter than the drives: the rest default, never a disk twice
        let short = try title(3, [("plan", .array([.number("1")]))])
        XCTAssertEqual(DrivePlan.plan(short, testMachines), [.disk(1), .empty, .disk(2)])
        // a bad entry (no such disk) is the default
        let bad = try title(2, [("plan", .array([.number("7"), .number("-1")]))])
        XCTAssertEqual(DrivePlan.plan(bad, testMachines), [.disk(0), .empty])
    }

    func testChooseSwaps() {
        let p: [Slot] = [.disk(0), .disk(1)]
        XCTAssertEqual(DrivePlan.choose(p, drive: 0, .disk(1)), [.disk(1), .disk(0)])
        XCTAssertEqual(DrivePlan.choose(p, drive: 0, .empty), [.empty, .disk(1)])
        XCTAssertEqual(DrivePlan.choose(p, drive: 1, .mine("Saves")), [.disk(0), .mine("Saves")])
    }

    func testRecordChanges() throws {
        let t = try title(3)
        let rec = t.record!
        XCTAssertEqual(DrivePlan.withDrives(rec, t, testMachines, 1)["drives"]?.compact, "1")
        XCTAssertNil(DrivePlan.withDrives(rec, t, testMachines, 3)["drives"])               // its default: taken out
        let p = DrivePlan.withPlan(rec, t, testMachines, [.disk(2), .empty, .mine("Saves")])["plan"]
        XCTAssertEqual(p?.compact, "[2,-1,\"Saves\"]")
        XCTAssertNil(DrivePlan.withPlan(rec, t, testMachines, DrivePlan.plan(t, testMachines))["plan"])   // the default: out
    }

    func testPlayMountsThePlan() throws {
        let t = try title(6, [("drives", .number("2")), ("plan", .array([.number("5"), .number("1")]))])
        let pt = DrivePlan.playTitle(t, testMachines)
        let plan = try PlayPlan.make(pt, current: Steps.parseOptions(opts), machines: machinesD)
        XCTAssertEqual(plan.whileHeld.filter { $0.hasPrefix("mount") || $0.hasPrefix("eject") },
                       ["mount 0 Games/W/Wb_Disk6.adf", "mount 1 Games/W/Wb_Disk2.adf", "eject 2", "eject 3"])
        XCTAssertTrue(plan.whileHeld.contains("set D 1"))
        XCTAssertFalse(plan.whileHeld.contains { $0.hasPrefix("set P") })
    }

    func testMachineDNotSentAsOption() throws {
        let pt = DrivePlan.playTitle(try title(3, profile: "A500 2DF"), machinesD)
        let plan = try PlayPlan.make(pt, current: Steps.parseOptions(opts), machines: machinesD)
        XCTAssertEqual(plan.whileHeld.filter { $0.hasPrefix("set D") }, ["set D 1"])   // its count, once
    }

    /// The fake Pico, with `ls Saved` answered from `lsLines`.
    final class SavedShell: ShellRunner {
        let inner = FakeShell()
        var lsLines = ["Saves.adf", "OK 1"]
        func run(_ commands: [String], stopWhen: ((CommandReply) -> Bool)?) async -> BatchResult {
            guard commands == ["ls Saved"] else { return await inner.run(commands, stopWhen: stopWhen) }
            var r = BatchResult(link: .wifi)
            r.sentAny = true
            r.replies.append(CommandReply(command: "ls Saved", lines: lsLines, elapsed: 0))
            return r
        }
    }

    func testMyDiskInPlanWritableAndChecked() async throws {
        let t = try title(2, [("plan", .array([.number("0"), .string("Saves")]))])
        let pt = DrivePlan.playTitle(t, testMachines)
        XCTAssertTrue(pt.writable)
        // on the card: plays with writing on
        let fake = SavedShell()
        let r = await Steps.play(pt, on: fake, machines: testMachines, settleMs: 0)
        XCTAssertTrue(r.ok, r.lines.joined(separator: "\n"))
        XCTAssertTrue(fake.inner.log.contains("set P 0"))
        XCTAssertTrue(fake.inner.log.contains("mount 1 Saved/Saves.adf"))
        // not on the card: refused before anything changes
        fake.inner.log.removeAll()
        fake.lsLines = ["Other.adf", "OK 1"]
        let r2 = await Steps.play(pt, on: fake, machines: testMachines, settleMs: 0)
        XCTAssertFalse(r2.ok)
        XCTAssertFalse(fake.inner.log.contains("reset hold"))
    }

    func testEditDiskNames() throws {
        let rec = try title(3).record!
        let (d, why) = TitleListWriter.check(.init(title: "Wb", developer: "", publisher: "", year: "", description: "",
                                                   aga: false, diskNames: ["Extras", " ", "Fonts"]))
        XCTAssertNil(why)
        let out = TitleListWriter.withDetails(rec, d!)["disks"]!.array!.map { $0["label"]!.compact }
        XCTAssertEqual(out, ["\"Extras\"", "\"2\"", "\"Fonts\""])
        XCTAssertNil(TitleListWriter.check(.init(title: "Wb", developer: "", publisher: "", year: "", description: "",
                                                 aga: false, diskNames: [String(repeating: "x", count: 13)])).0)
        XCTAssertNil(TitleListWriter.check(.init(title: "Wb", developer: "", publisher: "", year: "", description: "",
                                                 aga: false, diskNames: ["a/b"])).0)
        // no names given: the labels stay
        let kept = TitleListWriter.withDetails(rec, .init(title: "Wb", developer: "", publisher: "", year: "",
                                                          description: "", aga: false))
        XCTAssertEqual(kept["disks"], rec["disks"])
    }
}
