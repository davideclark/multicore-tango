import XCTest
@testable import RetroNano

/// The multicore board: what runs, switching, when the card may be written (Android's AcornTest parts and Board).
@MainActor
final class BoardTests: XCTestCase {
    func testGroupedReplies() {
        XCTAssertEqual(groupSize("a\rb\rc"), 3)
        XCTAssertEqual(groupSize("name"), 1)
        let text = "key 04 tap\nOK\n> key 05 tap\nOK\n> "
        XCTAssertNil(ShellReply.beforePrompt(text, n: 3))
        XCTAssertEqual(ShellReply.beforePrompt(text, n: 2), "key 04 tap\nOK\n> key 05 tap\nOK")
        XCTAssertEqual(ShellReply.beforePrompt(text), "key 04 tap\nOK")
        XCTAssertEqual(ShellReply.beforePrompt("> "), "")
        XCTAssertEqual(ShellReply.beforePrompt("> x\n> ", n: 2), "> x")
    }

    func testWhenTheCardMayBeWritten() {
        XCTAssertNil(Cores.writeBlock(Cores.parse(["running: amiga", "saved: amiga"])))
        XCTAssertNil(Cores.writeBlock(Cores.parse(["running: beeb", "card shared while it runs"])))
        XCTAssertEqual(Cores.writeBlock(Cores.parse(["running: beeb"])), "acorn")
        XCTAssertEqual(Cores.writeBlock(Cores.parse(["running: atom", "card shared while it runs (reading only)"])), "atom")
        XCTAssertTrue(Cores.parse(["ERROR: unknown command (try 'help')"]).onlyAmiga)
        XCTAssertNotNil(Cores.writeBlock(Cores.parse([])))
        XCTAssertEqual(Cores.parse(["running: c64 (since 12 s)"]).running, "c64")
    }

    func testStuckBoardIsToldInPlainWords() {
        let n = Cores.parse(["ERROR: no acorn-tango core is running", "2 ms: fpga ok", "32089 ms: c64 did not hand over"])
        XCTAssertEqual(n.error, "The board got stuck while changing machine. Switch its power off and on.")
        XCTAssertEqual(Cores.parse(["ERROR: no acorn-tango core is running"]).error,
                       "No machine is running on the board. If this stays, switch its power off and on.")
    }

    func testWhenTheCardMayBeRead() {
        XCTAssertTrue(SystemSession.mayRead(nil))
        XCTAssertTrue(SystemSession.mayRead(Cores.parse(["running: amiga"])))
        XCTAssertTrue(SystemSession.mayRead(Cores.parse(["running: c64"])))
        XCTAssertTrue(SystemSession.mayRead(Cores.parse(["running: beeb", "card shared while it runs"])))
        XCTAssertFalse(SystemSession.mayRead(Cores.parse(["running: electron"])))
    }

    func testWhichCommandsPassOnAnyMachine() {
        for c in ["machine", "machine atom", "name", "wifi status", "update", "padmap show games/1", "lib version",
                  "lib acorn changes 3", "fav", "fav acorn"] {
            XCTAssertTrue(ConnectorShell.whole(c, ConnectorShell.acornToo), c)
        }
        for c in ["mount 0 x.adf", "reset hold", "set K 1", "fav add games/1", "lib put games/1 A 3 x.json", "favourite"] {
            XCTAssertFalse(ConnectorShell.whole(c, ConnectorShell.acornToo), c)
        }
        for c in ["lib put games/1 A 3 x.json", "fav add games/1", "padmap set games/1 1 a fire"] {
            XCTAssertNotNil(c.range(of: ConnectorShell.listsPattern, options: .regularExpression), c)
        }
        XCTAssertNil("mount 0 x".range(of: ConnectorShell.listsPattern, options: .regularExpression))
        XCTAssertNil(ConnectorShell.blocked(Cores.parse(["running: amiga"])))
        XCTAssertEqual(ConnectorShell.blocked(Cores.parse(["running: atom"])),
                       "The Atom is running, and saving would restart it: change to another machine first.")
    }

    func testUpdateText() {
        XCTAssertNil(UpdateInfo.parse(["ERROR: unknown command"]))
        XCTAssertEqual(UpdateInfo.parse(["installed 0", "ERROR: no stick"]), UpdateInfo(text: "No update installed yet.", offered: nil))
        XCTAssertEqual(UpdateInfo.parse(["installed 26", "release 27", "text C64 hand-over"]),
                       UpdateInfo(text: "Update 26 is installed. On the stick: update 27, C64 hand-over", offered: 27))
        XCTAssertEqual(UpdateInfo.parse(["installed 27", "release 27"]), UpdateInfo(text: "Update 27 is installed.", offered: nil))
        XCTAssertEqual(UpdateInfo.parse(["installed 27", "ERROR: bad checksum"]),
                       UpdateInfo(text: "Update 27 is installed. The stick: bad checksum", offered: nil))
    }

    // MARK: - Switching, against a fake Pico

    /// A board that runs `running`; `machine <x>` starts x after `restartPolls` more questions (none answered meanwhile).
    final class FakeBoard {
        var running: String
        var answer: String? = "OK: switching to"
        var restartPolls = 2
        /// After its first answer on the new machine the Pico restarts again: so many questions go unanswered.
        var secondRestart = 0
        private var switched = false
        var sent: [String] = []
        private var pending: String?
        init(_ running: String) { self.running = running }

        func send(_ commands: [String]) -> BatchResult {
            var r = BatchResult(link: .wifi)
            for c in commands {
                sent.append(c)
                if let p = pending {
                    if restartPolls > 0 { restartPolls -= 1; r.failure = .connectFailed("restarting"); return r }
                    running = p; pending = nil; switched = true
                } else if switched, secondRestart > 0 {
                    secondRestart -= 1; r.failure = .disconnected("the connection has timed out"); return r
                }
                r.sentAny = true
                if c == "machine" {
                    r.replies.append(CommandReply(command: c, lines: ["running: \(running)"], elapsed: 0))
                } else if c.hasPrefix("machine ") {
                    pending = String(c.dropFirst(8))
                    if let answer { r.replies.append(CommandReply(command: c, lines: [answer + " " + pending!], elapsed: 0)) }
                    else { r.failure = .noPrompt(command: c, partial: "") }
                }
            }
            return r
        }
    }

    private func board(_ fake: FakeBoard) -> Board {
        let b = Board(send: { commands, _ in fake.send(commands) })
        b.firstWait = .milliseconds(1)
        b.pollEvery = .milliseconds(1)
        b.settle = .milliseconds(1)
        b.switchTime = 2
        return b
    }

    func testSwitchWaitsUntilTheNewMachineRuns() async throws {
        let fake = FakeBoard("atom")
        let b = board(fake)
        var said = [String]()
        let changed = try await b.switchTo("amiga") { said.append($0) }
        XCTAssertTrue(changed)
        XCTAssertEqual(b.running, "amiga")
        XCTAssertEqual(said, ["Changing to the Amiga: about 15 seconds"])
        XCTAssertEqual(fake.sent.prefix(2), ["machine", "machine amiga"])
    }

    /// Nigel-1, 2026-12-24: the Pico answered, restarted once more, and Play's next question was cut off.
    func testSwitchOutlastsASecondRestart() async throws {
        let fake = FakeBoard("amiga")
        fake.secondRestart = 2
        let b = board(fake)
        let changed = try await b.switchTo("beeb") { _ in }
        XCTAssertTrue(changed)
        XCTAssertEqual(fake.secondRestart, 0)
        XCTAssertEqual(b.running, "beeb")
    }

    func testNoSwitchWhenItRunsAlready() async throws {
        let fake = FakeBoard("amiga")
        let changed = try await board(fake).switchTo("amiga") { _ in }
        XCTAssertFalse(changed)
        XCTAssertEqual(fake.sent, ["machine"])
    }

    func testNoAnswerToTheSwitchIsNoFailure() async throws {
        let fake = FakeBoard("beeb")
        fake.answer = nil      // it restarted before its answer was out
        let changed = try await board(fake).switchTo("amiga") { _ in }
        XCTAssertTrue(changed)
    }

    func testRefusedSwitch() async {
        let fake = FakeBoard("beeb")
        fake.answer = "ERROR: no such core in flash:"
        do {
            try await board(fake).switchTo("c64") { _ in }
            XCTFail("should throw")
        } catch {
            XCTAssertEqual("\(error)", "ERROR: no such core in flash: c64")
        }
    }

    func testOnlyAnAmiga() async {
        let b = Board(send: { commands, _ in
            BatchResult(replies: commands.map { CommandReply(command: $0, lines: ["ERROR: unknown command (try 'help')"], elapsed: 0) }, sentAny: true)
        })
        do {
            try await b.switchTo("beeb") { _ in }
            XCTFail("should throw")
        } catch {
            XCTAssertEqual("\(error)", "This board has only an Amiga.")
        }
    }

    func testOneJobAtATime() async {
        let b = Board(send: { _, _ in BatchResult() })
        final class Order { var items = [String]() }
        let order = Order()
        let first = Task { await b.act { _ in order.items.append("1 start"); try? await Task.sleep(for: .milliseconds(50)); order.items.append("1 end") } }
        try? await Task.sleep(for: .milliseconds(10))
        let second = Task { await b.act { _ in order.items.append("2") } }
        _ = await (first.value, second.value)
        XCTAssertEqual(order.items, ["1 start", "1 end", "2"])
        XCTAssertFalse(b.job.isLocked)
    }

    /// The phone stays awake as long as a job has the board, also when the next one takes over.
    func testAwakeWhileAJobRuns() async {
        let job = JobLock()
        XCTAssertFalse(UIApplication.shared.isIdleTimerDisabled)
        await job.lock()
        XCTAssertTrue(UIApplication.shared.isIdleTimerDisabled)
        let next = Task { await job.lock() }
        await Task.yield()
        job.unlock()
        await next.value
        XCTAssertTrue(UIApplication.shared.isIdleTimerDisabled)
        job.unlock()
        XCTAssertFalse(UIApplication.shared.isIdleTimerDisabled)
    }
}
