import XCTest
@testable import RetroNano

/// The Acorn side against what the web launcher does (acorn_cases.json is made by its own code), as Android's AcornTest.
@MainActor
final class AcornTests: XCTestCase {
    private var cases: JSONValue!
    private var sys: AcornSystem!

    override func setUp() async throws {
        let url = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "acorn_cases", withExtension: "json"))
        cases = try JSONValue.parse(String(contentsOf: url, encoding: .utf8))
        sys = try AcornSystem.parse(XCTUnwrap(cases["system"]).compact)
    }

    private func machine(_ id: String) throws -> AcornSystem.Machine { try XCTUnwrap(sys.machines[id]) }

    func testTypesTheSameKeysAsTheWebLauncher() throws {
        let typed = try XCTUnwrap(cases["typed"]?.array)
        XCTAssertEqual(typed.count, 16)
        for c in typed {
            let line = try XCTUnwrap(c["line"]?.string)
            let keys = try AcornPlay.keyCommands(line, machine(XCTUnwrap(c["machine"]?.string)))
            XCTAssertEqual(keys, c["keys"]?.array?.compactMap(\.string), line)
            XCTAssertEqual(AcornPlay.grouped(keys), c["grouped"]?.array?.compactMap(\.string), line)
        }
    }

    func testStartsAFileAsTheWebLauncher() throws {
        let d = try XCTUnwrap(cases["disk"])
        let files = AcornPlay.files(d)
        let want = try XCTUnwrap(cases["lines"]?.members)
        XCTAssertEqual(files.count, want.count)
        for (name, line) in want {
            XCTAssertEqual(AcornPlay.fileLine(d, try XCTUnwrap(files.first { $0.name == name })), line.string)
        }
    }

    func testOrderOfAPlay() throws {
        XCTAssertEqual(sys.dinMs, 1200)
        XCTAssertEqual(try machine("beeb").bootMs, 2500)
        let s = AcornPlay.Start(lines: [#"OS."DIN 0 1":OS."DIN 2 3""#], shift: true)
        let c = try AcornPlay.commands(sys, machine("beeb"), s, ["1": ["cross": "28"]], copro: true, fresh: true)
        XCTAssertEqual(c.prefix(2), ["padmap clear", "set C 0"])
        XCTAssertGreaterThan(try XCTUnwrap(c.firstIndex(of: "reset")), 1)      // the co-processor goes with a full reset only
        XCTAssertEqual(c.suffix(6), ["pause 2400", "key e1 down", "key 45 tap", "pause 2000", "key release", "padmap set 2 cross 28"])
        for x in ["beeb", "master"] { for l in AcornPlay.joystickTest.lines { _ = try AcornPlay.keyCommands(l, machine(x)) } }
        let one = AcornPlay.Start(lines: ["A"], shift: false)
        XCTAssertFalse(try AcornPlay.commands(sys, machine("beeb"), one, [:], copro: false, fresh: true).contains("reset"))
        XCTAssertTrue(try AcornPlay.commands(sys, machine("beeb"), one, [:], copro: false, fresh: false).contains("reset"))
        let atom = try AcornPlay.commands(sys, machine("atom"), .init(lines: ["A", "B"], shift: false), [:], copro: false, fresh: false)
        XCTAssertFalse(atom.contains("reset"))
        XCTAssertFalse(atom.contains("key e0 down"))
        XCTAssertThrowsError(try AcornPlay.keyCommands("é", machine("beeb")))
    }

    func testGroupedReplies() {
        let text = "key 04 tap\nOK\n> key 05 tap\nOK\n> "
        XCTAssertTrue(AcornPlay.ok("key 04 tap\rkey 05 tap", ShellReply.lines(ShellReply.beforePrompt(text, n: 2)!, command: "key 04 tap")))
        XCTAssertFalse(AcornPlay.ok("key 04 tap\rkey 05 tap", ["OK"]))
        XCTAssertFalse(AcornPlay.ok("a\rb", ["OK", "> ERROR: no", "OK"]))
    }

    func testChangesOfTwoLaunchers() throws {
        typealias C = AcornChanges
        let a = C.add([], id: "beeb/1", field: "notes", value: .string("new"), onCard: .string("old"))
        XCTAssertEqual(a, [C.Change(id: "beeb/1", field: "notes", value: .string("new"), base: .string("old"))])
        XCTAssertEqual(C.add(a, id: "beeb/1", field: "notes", value: .string("newer"), onCard: .string("new")).map(\.base), [.string("old")])
        XCTAssertTrue(C.add(a, id: "beeb/1", field: "notes", value: .string("old"), onCard: .string("old")).isEmpty)
        XCTAssertTrue(C.mayPut(a[0], .string("old")))
        XCTAssertTrue(C.mayPut(a[0], .string("new")))
        XCTAssertFalse(C.mayPut(a[0], .string("theirs")))
        let rec = try JSONValue.parse(#"{"title":"T","unknown":"kept","notes":"x"}"#)
        XCTAssertEqual(C.withField(rec, "notes", .string("")).compact, #"{"title":"T","unknown":"kept"}"#)
        // the order of an object's fields says nothing
        XCTAssertTrue(C.same(try JSONValue.parse(#"{"1":{"a":"1","b":"2"}}"#), try JSONValue.parse(#"{"1":{"b":"2","a":"1"}}"#)))
        for nothing in [JSONValue.null, .bool(false), .string(""), .object([])] { XCTAssertNil(C.norm(nothing)) }
    }

    func testControls() throws {
        let maps: AcornPlay.Controls = ["2": [:], "1": ["up": "52", "cross": "fire"]]
        let r = AcornControlsView.record(maps)
        XCTAssertEqual(r.compact, #"{"1":{"cross":"fire","up":"52"}}"#)
        XCTAssertEqual(AcornPlay.controls(.object([("controls", r)])), ["1": ["up": "52", "cross": "fire"]])
        XCTAssertEqual(AcornPads.target("beeb", "28"), "key Return")
        XCTAssertEqual(AcornPads.target("atom", "43"), "key 43, not on this machine")
        XCTAssertEqual(AcornPads.unmapped("lup", [:]), "as the D-pad")
        XCTAssertEqual(AcornPads.unmapped("lup", ["ldown": "28"]), "joystick up")
        XCTAssertEqual(AcornPads.keys("beeb")[0].map(\.usage).prefix(3), ["43", "3a", "3b"])
    }

    // MARK: - A list on the phone and a pretended Pico

    /// Answers as the Pico: `machine`, `set`, favourites, keys.
    private final class Pico {
        var running = "beeb"
        var favs: Set<String> = []
        var sent: [String] = []
        var fail: String?
        func run(_ commands: [String], _ stop: ((CommandReply) -> Bool)?) -> BatchResult {
            var r = BatchResult(link: .wifi)
            for c in commands where pauseMilliseconds(c) == nil {
                sent.append(c)
                r.sentAny = true
                var lines = Array(repeating: "OK", count: groupSize(c))
                if c == "machine" { lines = ["running: \(running)", "card shared while it runs"] }
                else if c.hasPrefix("machine ") { running = String(c.dropFirst(8)); lines = ["OK: switching to \(running)"] }
                else if c == "set" { lines = ["T=0 C=1 D=0"] }
                else if c == "fav acorn" { lines = favs.sorted().map { "fav \($0)" } + ["OK"] }
                else if c.hasPrefix("fav acorn add ") { favs.insert(String(c.dropFirst(14))) }
                else if c.hasPrefix("fav acorn remove ") { favs.remove(String(c.dropFirst(17))) }
                if c == fail { lines = ["ERROR: no"] }
                let reply = CommandReply(command: c, lines: lines, elapsed: 0)
                r.replies.append(reply)
                if stop?(reply) == true { break }
            }
            return r
        }
    }

    private func board(_ p: Pico) -> Board {
        let b = Board(send: { c, stop in p.run(c, stop) })
        b.firstWait = .milliseconds(1)
        b.pollEvery = .milliseconds(1)
        b.settle = .milliseconds(1)
        return b
    }

    func testPlayOnAnotherMachine() async throws {
        let p = Pico()
        p.running = "amiga"
        let b = board(p)
        var first = 0
        let log = await AcornPlay.play(b, sys, "master", .init(lines: ["A"], shift: false), [:], id: "beeb/7") { _ in first += 1 }
        XCTAssertTrue(log.ok, "\(log.lines)")
        XCTAssertEqual(first, 1)
        XCTAssertEqual(b.live, "beeb/7")
        XCTAssertTrue(p.sent.contains("machine master"))
        XCTAssertTrue(p.sent.contains("set C 0"))
        XCTAssertFalse(b.job.isLocked)
        // a command that fails: nothing after it, and no key left down
        p.sent = []
        p.fail = "reset"
        let bad = await AcornPlay.play(b, sys, "master", .init(lines: ["A"], shift: false), [:], id: "beeb/7") { _ in }
        XCTAssertFalse(bad.ok)
        XCTAssertEqual(p.sent.suffix(2), ["reset", "key release"])
        XCTAssertNil(b.live)
    }

    private func makeList(_ id: UUID) throws -> URL {
        let root = systemCacheRoot(systemID: id, remoteRoot: TitleList.acornRemote)
        for s in ["beeb", "disks"] { try FileManager.default.createDirectory(at: root.appendingPathComponent(s), withIntermediateDirectories: true) }
        func write(_ rel: String, _ text: String) throws { try Data(text.utf8).write(to: root.appendingPathComponent(rel)) }
        try write("version.txt", "3\nbeeb/Z 3\ndisks/0 1\nsystem 1\n")
        try write("system.json", XCTUnwrap(cases["system"]).compact)
        try write("beeb/Z.txt", #"1209"# + "\t3\t" + #"{"title":"Zalaga","entry":1209,"section":"beeb","folder":"Z","key":"beeb/ZALAGA","publisher":"Aardvark","profile":"beeb","disk":27,"start":{"type":["A"]},"tested":"2026-12-21","added":{"file":"x.ssd"},"media":{"shot":"media/beeb/12/1209/shot.webp","phone":"packs/beeb/Z.pack"}}"# + "\n")
        try write("disks/0.txt", ["27\t1\t" + #"{"title":"Disk of games","profile":"beeb","files":[]}"#,
                                  "28\t1\t" + #"{"title":"A magazine","profile":"beeb","more":true}"#,
                                  "29\t1\t" + #"{"title":"Half","profile":"beeb","adding":true}"#].joined(separator: "\n") + "\n")
        return root
    }

    func testReadsTheList() async throws {
        let id = UUID()
        _ = try makeList(id)
        defer { try? FileManager.default.removeItem(at: systemCacheRoot(systemID: id, remoteRoot: "")) }
        let lib = Library(systemID: id, acorn: true)
        await lib.reloadIfChanged()
        XCTAssertNil(lib.error)
        XCTAssertNotNil(lib.acornSystem)
        XCTAssertEqual(lib.index?.sections.map(\.name), ["Beeb games", "Demos, magazines and more"])
        XCTAssertEqual(lib.titles("disks").map(\.title), ["A magazine"])
        XCTAssertEqual(lib.titles("disks").first?.publisher, "Disk 28")
        XCTAssertEqual(Set(lib.acornDisks.keys), [27, 28])
        XCTAssertEqual(Set(lib.acornAdding.keys), [29])
        let t = try XCTUnwrap(lib.titles("beeb").first)
        XCTAssertEqual(AcornTitles.id(t), "beeb/1209")
        XCTAssertEqual(AcornTitles.disk(t), 27)
        XCTAssertEqual(t.acorn?.tested, "2026-12-21")
        XCTAssertEqual(t.added, true)
        XCTAssertEqual(t.shot, "beeb/1209/shot-phone.jpg")
        XCTAssertEqual(lib.current(try XCTUnwrap(lib.acornDisks[27]))?.title, "Disk of games")
    }

    func testChangesWaitAreShownAndSaved() async throws {
        let id = UUID()
        _ = try makeList(id)
        let base = systemCacheRoot(systemID: id, remoteRoot: "")
        defer { try? FileManager.default.removeItem(at: base) }
        let lib = Library(systemID: id, acorn: true)
        await lib.reloadIfChanged()
        let sync = LibrarySync(systemID: id, folder: TitleList.acornRemote)
        let p = Pico()
        p.running = "atom"
        let b = board(p)
        let file = base.appendingPathComponent("acorn-changes.json")
        let changes = AcornChanges(file: file, library: lib, sync: sync, board: b, host: { nil })
        let t = lib.titles("beeb")[0]
        changes.change(t, "fav", AcornChanges.on)
        changes.change(t, "tested", nil as JSONValue?)
        XCTAssertEqual(changes.favourites, ["beeb/1209"])
        XCTAssertNil(changes.view(t).acorn?.tested)
        XCTAssertEqual(changes.pending.count, 2)
        // the Atom runs: they wait, and nothing is written
        let saved = await changes.flush(force: false)
        XCTAssertFalse(saved)
        XCTAssertEqual(changes.why, "atom")
        XCTAssertTrue(changes.held)
        XCTAssertFalse(p.sent.contains { $0.hasPrefix("fav acorn") || $0.hasPrefix("lib") })
        // kept over a restart of the app
        XCTAssertEqual(AcornChanges(file: file, library: lib, sync: sync, board: b, host: { nil }).pending, changes.pending)
        // taken back: nothing to save
        changes.change(t, "tested", text: "2026-12-21")
        changes.change(t, "fav", nil as JSONValue?)
        XCTAssertTrue(changes.pending.isEmpty)
        let done = await changes.flush(force: false)
        XCTAssertTrue(done)
    }

    func testDayInWords() {
        XCTAssertEqual(AcornTitleView.today(Date(timeIntervalSince1970: 1_798_156_800), TimeZone(identifier: "UTC")!), "2026-12-25")
    }

    /// The real list, where this Mac has it (from the NAS, git-ignored): every title is read and can be started.
    func testRealList() async throws {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .appendingPathComponent("../../../launcher/data/acorn/card/Launcher/acorn").standardized
        guard FileManager.default.fileExists(atPath: root.appendingPathComponent("version.txt").path) else {
            throw XCTSkip("the Acorn list isn't on this Mac")
        }
        let t0 = Date()
        let lib = try XCTUnwrap(Library.read(root, acorn: true))
        print("Acorn list read in \(Int(Date().timeIntervalSince(t0) * 1000)) ms")
        let real = try XCTUnwrap(lib.acornSystem)
        let games = lib.sections.filter { $0.key != "disks" }.values.joined()
        XCTAssertEqual(games.count + lib.disks.count + lib.adding.count, 3555)
        var started = 0
        for t in Array(games) + Array(lib.disks.values) {
            let rec = try XCTUnwrap(t.record)
            let m = try XCTUnwrap(real.machines[AcornPlay.machineOf(rec)])
            for line in try AcornPlay.startOf(rec, m.id).lines { _ = try AcornPlay.keyCommands(line, m) }
            for f in AcornPlay.files(rec) { _ = AcornPlay.fileLine(rec, f) }
            started += 1
        }
        XCTAssertEqual(started, games.count + lib.disks.count)
    }

    /// Against a real board over WiFi, only with ACORN_HOST set (TEST_RUNNER_ACORN_HOST=<ip>): the list is fetched and the
    /// favourites read. Reads only; starts and stops nothing.
    func testListLive() async throws {
        guard let host = ProcessInfo.processInfo.environment["ACORN_HOST"] else { throw XCTSkip("ACORN_HOST not set") }
        let id = UUID()
        defer { try? FileManager.default.removeItem(at: systemCacheRoot(systemID: id, remoteRoot: "")) }
        let sync = LibrarySync(systemID: id, folder: TitleList.acornRemote)
        await sync.sync(host: host)
        for l in sync.log { print("LIVE log: \(l)") }
        let lib = Library(systemID: id, acorn: true)
        await lib.reloadIfChanged()
        XCTAssertNil(lib.error)
        XCTAssertGreaterThan(lib.titles("beeb").count, 1000)
    }
}
