import XCTest
@testable import RetroNano

/// The machines as the title list's system.json defines them (Amiga-1, 2026-12-08).
let testMachines: [String: [String: Int]] = [
    "A500": ["T": 0, "Z": 0, "C": 0, "K": 0, "Y": 0, "X": 1, "Q": 0],
    "A500 1MB": ["T": 0, "Z": 0, "C": 2, "K": 0, "Y": 1, "X": 0, "Q": 0],
    "A500+": ["T": 0, "Z": 0, "C": 2, "K": 2, "Y": 1, "X": 0, "Q": 0],
    "A1200": ["T": 1, "Z": 0, "C": 3, "K": 1, "Y": 3, "X": 0, "Q": 0],
    "A1200 4MB": ["T": 1, "Z": 0, "C": 3, "K": 1, "Y": 3, "X": 0, "Q": 2],
]

/// The Play order against a fake Pico shell: the same six cases as `tools/check_play_order.py`.
@MainActor
final class FakeShell: ShellRunner {
    static let opts = "T=0 Z=0 C=0 K=0 Y=0 X=1 Q=0 D=1 P=1 I=0 N=0 A=2"

    /// Every command that reached the "Pico", in order (the `set` read included).
    var log: [String] = []
    /// Each batch as asked for (one session each), pauses included.
    var batches: [[String]] = []
    var failOn: String?
    /// The connection dies right after this command arrives (it reached the Pico; no reply).
    var dropAfter: String?
    var oldFirmware = false
    /// What `fav` answers.
    var favReply: [String] = []
    /// This many batches fail to connect before anything is sent.
    var connectFailures = 0

    func run(_ commands: [String], stopWhen: ((CommandReply) -> Bool)?) async -> BatchResult {
        batches.append(commands)
        var r = BatchResult(link: .bluetooth)
        if connectFailures > 0 {
            connectFailures -= 1
            r.failure = .connectFailed("simulated")
            return r
        }
        for cmd in commands {
            if pauseMilliseconds(cmd) != nil { continue }
            log.append(cmd)
            r.sentAny = true
            if let d = dropAfter, cmd.hasPrefix(d) {
                dropAfter = nil
                r.failure = .disconnected("simulated drop")
                return r
            }
            let lines: [String]
            if let f = failOn, cmd.hasPrefix(f) {
                lines = ["ERROR: simulated failure"]
            } else if cmd.hasPrefix("padmap"), oldFirmware {
                lines = ["ERROR: unknown command (try 'help')"]
            } else if cmd.hasPrefix("fav"), oldFirmware {
                lines = ["ERROR: unknown command (try 'help')"]
            } else if cmd == "fav" {
                lines = favReply
            } else if cmd == "set" {
                lines = [Self.opts]
            } else if cmd.hasPrefix("padmap load") {
                lines = ["OK 4 mapped"]
            } else {
                lines = ["OK"]
            }
            let reply = CommandReply(command: cmd, lines: lines, elapsed: 0)
            r.replies.append(reply)
            if let stopWhen, stopWhen(reply) { break }
        }
        return r
    }

    var changes: [String] { log.filter { $0 != "set" } }
}

@MainActor
final class PlayOrderTests: XCTestCase {
    let game = PlayTitle(title: "Pinball Dreams", section: "games", entry: 1583,
                         disks: ["Games/P/Pinball Dreams_Disk1.adf", "Games/P/Pinball Dreams_Disk2.adf"])
    let hddTitle = PlayTitle(title: "Workbench 3.1 Networking", section: "workbench", entry: 3, profile: "A1200",
                             hdd: ["HDF/wb31.hdf", "HDF/net.hdf"])

    private func lastChange(_ log: [String]) -> Int {
        log.lastIndex { $0.hasPrefix("mount") || $0.hasPrefix("eject") || $0.hasPrefix("set ") }!
    }

    // 1: a floppy game with a pad mapping
    func testFloppyGame() async {
        let fake = FakeShell()
        let r = await Steps.play(game, on: fake, machines: testMachines, settleMs: 0)
        let log = fake.changes
        XCTAssertEqual(log.first, "reset hold")
        XCTAssertTrue(log.contains("mount 0 Games/P/Pinball Dreams_Disk1.adf"))
        let pm = log.firstIndex(of: "padmap load games/1583")
        XCTAssertNotNil(pm)
        XCTAssertGreaterThan(pm!, lastChange(log))
        XCTAssertLessThan(pm!, log.firstIndex(of: "reset release")!)
        XCTAssertEqual(log.last, "reset release")
        XCTAssertTrue(r.ok, r.lines.joined(separator: "\n"))
        XCTAssertEqual(r.profile, "A500")
    }

    // 2: the same on a Pico without padmap (older firmware)
    func testOlderPico() async {
        let fake = FakeShell()
        fake.oldFirmware = true
        let r = await Steps.play(game, on: fake, machines: testMachines, settleMs: 0)
        XCTAssertTrue(r.ok)
        XCTAssertEqual(fake.changes.last, "reset release")
        XCTAssertEqual(fake.changes.filter { $0 == "padmap load games/1583" }.count, 1)
        XCTAssertTrue(r.lines.contains("(this Pico has no pad mappings)"))
    }

    // 3: a failed padmap load does not stop the game either
    func testPadmapError() async {
        let fake = FakeShell()
        fake.failOn = "padmap"
        let r = await Steps.play(game, on: fake, machines: testMachines, settleMs: 0)
        XCTAssertTrue(r.ok)
        XCTAssertEqual(fake.changes.last, "reset release")
    }

    // 3b: the title is saved on the Pico's card last, still held (a power-on starts it again); a failed save does
    // not stop the game; one-off jobs (Update slave) are not saved
    func testSavedBeforeRelease() async {
        let fake = FakeShell()
        let r = await Steps.play(game, on: fake, machines: testMachines, settleMs: 0)
        let log = fake.changes
        XCTAssertEqual(log.firstIndex(of: "reset release")! - 1, log.firstIndex(of: "save quiet"))
        XCTAssertTrue(r.ok)
        let f2 = FakeShell()
        f2.failOn = "save"
        let r2 = await Steps.play(game, on: f2, machines: testMachines, settleMs: 0)
        XCTAssertTrue(r2.ok)
        XCTAssertEqual(f2.changes.last, "reset release")
        XCTAssertTrue(r2.lines.contains("(settings not saved)"))
        let f3 = FakeShell()
        var once = game
        once.save = false
        _ = await Steps.play(once, on: f3, machines: testMachines, settleMs: 0)
        XCTAssertFalse(f3.changes.contains("save quiet"))
    }

    // 4: hard-disk entry, Kickstart change
    func testHardDiskEntry() async {
        let fake = FakeShell()
        let r = await Steps.play(hddTitle, on: fake, machines: testMachines, settleMs: 1)
        let log = fake.changes
        XCTAssertEqual(log.first, "reset hold")
        XCTAssertTrue(log.contains("mount 4 HDF/wb31.hdf") && log.contains("mount 5 HDF/net.hdf"))
        XCTAssertLessThan(log.firstIndex(of: "mount 4 HDF/wb31.hdf")!, log.firstIndex(of: "mount 5 HDF/net.hdf")!)
        XCTAssertGreaterThan(log.firstIndex(of: "reset release")!, log.lastIndex { $0.hasPrefix("mount") }!)
        XCTAssertLessThan(log.firstIndex(of: "padmap load workbench/3")!, log.firstIndex(of: "reset release")!)
        XCTAssertTrue(log.contains("eject 0") && log.contains("eject 1"), "floppies empty so the hard disk boots")
        XCTAssertTrue(log.contains("set K 1"))
        XCTAssertEqual(log.last, "reset", "second reset after the Kickstart change")
        XCTAssertTrue(r.ok)
    }

    /// The plan itself: the pause between the hard disks is in it (a wait, not sent).
    func testPlanPausesBetweenHardDisks() throws {
        let plan = try PlayPlan.make(hddTitle, current: Steps.parseOptions([FakeShell.opts]), machines: testMachines)
        let m4 = plan.whileHeld.firstIndex(of: "mount 4 HDF/wb31.hdf")!
        XCTAssertEqual(plan.whileHeld[m4 + 1], "pause 500")
        XCTAssertEqual(plan.whileHeld[m4 + 2], "mount 5 HDF/net.hdf")
        XCTAssertTrue(plan.kickstartChanged)
    }

    // 5: a mount fails halfway: released, nothing after it, no padmap
    func testFailureHalfway() async {
        let fake = FakeShell()
        fake.failOn = "mount 4"
        let r = await Steps.play(hddTitle, on: fake, machines: testMachines, settleMs: 0)
        let log = fake.changes
        XCTAssertFalse(r.ok)
        XCTAssertEqual(log.last, "reset release")
        XCTAssertFalse(log.contains { $0.hasPrefix("mount 5") || $0.hasPrefix("padmap") })
        XCTAssertFalse(log.contains("reset"), "no second reset after a failure")
    }

    // 6: the connection dies right after 'reset hold' arrived
    func testDroppedAfterHold() async {
        let fake = FakeShell()
        fake.dropAfter = "reset hold"
        let r = await Steps.play(game, on: fake, machines: testMachines, settleMs: 0)
        let log = fake.changes
        XCTAssertFalse(r.ok)
        XCTAssertEqual(log.last, "reset release", "a release still follows on a fresh connection")
        XCTAssertEqual(log.filter { $0 == "reset hold" }.count, 1, "reset hold not resent")
    }

    // 7: the 'set' read cannot connect: nothing is changed, so no hold and no release
    func testNoConnectionChangesNothing() async {
        let fake = FakeShell()
        fake.connectFailures = 1
        let r = await Steps.play(game, on: fake, machines: testMachines, settleMs: 0)
        XCTAssertFalse(r.ok)
        XCTAssertTrue(fake.log.isEmpty)
    }

    // IDE goes off for a title without hard disks (left on, the hard disks take chip RAM: Pinball Illusions,
    // Banshee "out of memory"); a hard-disk title keeps its own I
    func testIdeOffForFloppyTitles() throws {
        let ideOn = Steps.parseOptions([FakeShell.opts.replacingOccurrences(of: "I=0", with: "I=1")])
        XCTAssertTrue(try PlayPlan.make(game, current: ideOn, machines: testMachines).whileHeld.contains("set I 0"))
        XCTAssertFalse(try PlayPlan.make(hddTitle, current: ideOn, machines: testMachines).whileHeld.contains { $0.hasPrefix("set I") })
    }

    // 8: the machine already matches: no set commands, P and D left alone
    func testNoChangesWhenMachineMatches() throws {
        let plan = try PlayPlan.make(game, current: Steps.parseOptions([FakeShell.opts]), machines: testMachines)
        XCTAssertFalse(plan.whileHeld.contains { $0.hasPrefix("set ") }, "\(plan.whileHeld)")
        XCTAssertFalse(plan.kickstartChanged)
    }

    func testUnsupportedRefused() async {
        var t = game
        t.unsupported = "needs a 68030"
        let fake = FakeShell()
        let r = await Steps.play(t, on: fake, machines: testMachines)
        XCTAssertFalse(r.ok)
        XCTAssertTrue(fake.log.isEmpty)
    }

    func testMyDiskNameRules() async {
        let fake = FakeShell()
        let bad = await Steps.myDisk(new: true, eject: false, drive: 1, name: "a/b", on: fake)
        XCTAssertFalse(bad.ok)
        XCTAssertTrue(fake.log.isEmpty)
        let good = await Steps.myDisk(new: true, eject: false, drive: 1, name: "  My   Saves ", on: fake)
        XCTAssertTrue(good.ok)
        XCTAssertEqual(fake.log, ["newdisk My Saves", "set P 0", "mount 1 Saved/My Saves.adf"])
    }

    func testInsertProtectsFirst() async {
        let fake = FakeShell()
        let r = await Steps.insert(game, disk: 1, drive: 0, protect: true, on: fake)
        XCTAssertTrue(r.ok)
        XCTAssertEqual(fake.log, ["set P 1", "mount 0 Games/P/Pinball Dreams_Disk2.adf"])
    }

    /// Play WHDLoad as the screens: hold, eject 0, whd (writes the launch floppy), then the WHDLoad machine's disks,
    /// the game's pad mapping, release.
    func testPlayWHDLoadOrder() async throws {
        let json = #"{"titles":[{"key":"M/Menace","title":"Menace","section":"games","entry":1201,"disks":[{"label":"1","path":"Games/M/Menace.adf"}],"profile":"A500","whd":{"title":"Menace","dir":"Games/Menace","launch":[{"label":"Menace","slave":"Menace.slave","command":"whd \"DH1:Games/Menace\" \"Menace.slave\""}]}}]}"#
        struct File: Decodable { var titles: [CatalogTitle] }
        let t = try JSONDecoder().decode(File.self, from: Data(json.utf8)).titles[0]
        let m = CatalogIndex.WHDMachine(workbench: "Workbench 3.1 HD", profile: "A1200", options: ["I": 1, "Q": 2, "N": 1],
                                        hdd: ["HDD/system.hdf", "HDD/games.hdf"], adf: "Launcher/whdlaunch.adf")
        let p = try XCTUnwrap(t.whdPlayTitle(t.whd!.launch![0], machine: m))
        let fake = FakeShell()
        let r = await Steps.play(p, on: fake, machines: testMachines, settleMs: 0)
        let log = fake.changes
        XCTAssertTrue(r.ok, r.lines.joined(separator: "\n"))
        XCTAssertEqual(Array(log.prefix(3)), ["reset hold", "eject 0", "whd \"DH1:Games/Menace\" \"Menace.slave\""])
        XCTAssertLessThan(log.firstIndex(of: "eject 0")!, log.firstIndex(of: "mount 0 Launcher/whdlaunch.adf")!)
        XCTAssertTrue(log.contains("mount 4 HDD/system.hdf") && log.contains("mount 5 HDD/games.hdf"))
        XCTAssertTrue(log.contains("set I 1") && log.contains("set N 1") && log.contains("set Q 2"))
        XCTAssertLessThan(log.firstIndex(of: "padmap load games/1201")!, log.firstIndex(of: "reset release")!)
    }

    /// Update slave as the screens: the WHDLoad machine with the update floppy in DF0, no whd command, the pad mapping.
    func testSlaveUpdateOrder() async throws {
        let json = #"{"titles":[{"key":"Z/Zyconix","title":"Zyconix","section":"games","entry":2515,"whd":{"title":"Zyconix","dir":"Z/Zyconix","launch":[{"label":"Zyconix","slave":"Zyconix.Slave"}],"update":{"adf":"Launcher/whdupdate/games-2515.adf","text":"Zyconix.Slave: Version 1.0 -> Version 1.2"}}}]}"#
        struct File: Decodable { var titles: [CatalogTitle] }
        let t = try JSONDecoder().decode(File.self, from: Data(json.utf8)).titles[0]
        XCTAssertEqual(t.whd?.update?.adf, "Launcher/whdupdate/games-2515.adf")
        let m = CatalogIndex.WHDMachine(workbench: "Workbench 3.1 HD", profile: "A1200", options: ["Q": 2],
                                        hdd: ["HDD/system.hdf", "HDD/games.hdf"], adf: "Launcher/whdlaunch.adf")
        let p = try XCTUnwrap(t.whdUpdatePlayTitle(machine: m))
        let fake = FakeShell()
        let r = await Steps.play(p, on: fake, machines: testMachines, settleMs: 0)
        let log = fake.changes
        XCTAssertTrue(r.ok, r.lines.joined(separator: "\n"))
        XCTAssertEqual(log.first, "reset hold")
        XCTAssertFalse(log.contains { $0.hasPrefix("whd ") })
        XCTAssertTrue(log.contains("mount 0 Launcher/whdupdate/games-2515.adf"))
        XCTAssertTrue(log.contains("mount 4 HDD/system.hdf") && log.contains("mount 5 HDD/games.hdf"))
        XCTAssertLessThan(log.firstIndex(of: "padmap load games/2515")!, log.firstIndex(of: "reset release")!)
        // the update floppy goes in writable, so the Amiga can mark it done (FakeShell's floppies are protected: P=1)
        XCTAssertTrue(log.contains("set P 0"))
        XCTAssertFalse(log.contains("set P 1"))
        // no update offered: no button
        let plain = json.replacingOccurrences(of: #","update":{"adf":"Launcher/whdupdate/games-2515.adf","text":"Zyconix.Slave: Version 1.0 -> Version 1.2"}"#, with: "")
        let t2 = try JSONDecoder().decode(File.self, from: Data(plain.utf8)).titles[0]
        XCTAssertNil(t2.whdUpdatePlayTitle(machine: m))
    }

    /// A Pico without the whd command (older firmware): stopped there, nothing mounted, released.
    func testPlayWHDLoadOnOlderPico() async throws {
        let m = CatalogIndex.WHDMachine(workbench: "W", profile: "A1200", options: nil, hdd: ["HDD/system.hdf"], adf: "Launcher/whdlaunch.adf")
        var p = PlayTitle(title: "X (WHDLoad)", section: "games", entry: 5, profile: m.profile, disks: [m.adf], hdd: m.hdd)
        p.prep = ["eject 0", "whd \"DH1:X\" \"X.slave\""]
        let fake = FakeShell()
        fake.failOn = "whd"
        let r = await Steps.play(p, on: fake, machines: testMachines, settleMs: 0)
        XCTAssertFalse(r.ok)
        XCTAssertFalse(fake.changes.contains { $0.hasPrefix("mount") })
        XCTAssertEqual(fake.changes.last, "reset release")
    }

    /// The command made in the app matches tools/whdlaunch.py pico_command() (lists without "command").
    func testWHDCommandMadeLikeWhdlaunch() throws {
        let json = #"{"title":"T","dir":"Games/Some Game","launch":[{"label":"x","slave":"Game.slave","args":["PRELOAD","a b","q\"x"]}]}"#
        let w = try JSONDecoder().decode(CatalogTitle.WHD.self, from: Data(json.utf8))
        XCTAssertEqual(w.command(for: w.launch![0]), #"whd "DH1:Games/Some Game" "Game.slave" PRELOAD "a b" "q\"x""#)
    }

    /// After a Kickstart change the release and the second reset go in the SAME session as the held steps, with the
    /// settle pause between them, as web/server.py: a new connection for each pushed the second reset past the
    /// first boot's Guru (Terminator 2 ADF -> WHDLoad, 2026-12-02).
    func testSecondResetInSameSessionAsRelease() async {
        let fake = FakeShell()
        let r = await Steps.play(hddTitle, on: fake, machines: testMachines, settleMs: 1500)
        XCTAssertTrue(r.ok)
        let main = fake.batches.first { $0.contains("reset hold") }!
        let rel = main.firstIndex(of: "reset release")!
        XCTAssertEqual(Array(main[rel...]), ["reset release", "pause 1500", "reset"])
        XCTAssertEqual(fake.batches.count, 2, "the set read, then one session for everything else")
        XCTAssertTrue(r.lines.contains("(second reset after 1500 ms: Kickstart changed)"))
    }

    /// No Kickstart change: no pause, no second reset; still one session.
    func testNoSecondResetWithoutKickstartChange() async {
        let fake = FakeShell()
        _ = await Steps.play(game, on: fake, machines: testMachines, settleMs: 1500)
        let main = fake.batches.first { $0.contains("reset hold") }!
        XCTAssertEqual(main.last, "reset release")
        XCTAssertFalse(main.contains { $0.hasPrefix("pause") })
    }
}
