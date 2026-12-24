import Foundation
import Observation

/// The machines a multicore board can run, by the Pico's names (`machine`), as the web launcher shows them.
enum Cores {
    static let order = ["amiga", "beeb", "master", "electron", "atom", "c64", "rescue"]
    static let names = ["amiga": "Amiga", "beeb": "BBC Micro", "master": "BBC Master", "electron": "Electron",
                        "atom": "Atom", "c64": "Commodore 64", "rescue": "rescue core"]
    static let acorn = ["beeb", "master", "electron", "atom"]
    static func name(_ id: String?) -> String { id.flatMap { names[$0] ?? $0 } ?? "?" }

    /// What `machine` says.
    struct Now: Equatable, Sendable {
        var running: String?
        var shares: Bool
        var onlyAmiga: Bool
        var error: String?
    }

    static func parse(_ lines: [String]) -> Now {
        // an Amiga board with its own firmware: no such command, so the Amiga is all there is
        if lines.contains(where: { $0.contains("unknown command") }) { return Now(running: "amiga", shares: false, onlyAmiga: true) }
        let m = lines.first { $0.hasPrefix("running: ") }
            .map { String($0.dropFirst("running: ".count)).trimmingCharacters(in: .whitespaces) }
            .map { String($0.prefix { $0 != " " }) }
        return Now(running: m, shares: lines.contains { $0.hasPrefix("card shared") }, onlyAmiga: false,
                   error: m == nil ? whyNone(lines) : nil)
    }

    /// No machine runs: what to do, not the Pico's trace.
    private static func whyNone(_ lines: [String]) -> String {
        if lines.contains(where: { $0.contains("did not hand over") }) {
            return "The board got stuck while changing machine. Switch its power off and on."
        }
        if lines.contains(where: { $0.contains("no acorn-tango core is running") }) {
            return "No machine is running on the board. If this stays, switch its power off and on."
        }
        let joined = lines.joined(separator: " ")
        return joined.isEmpty ? "the Pico doesn't say which machine runs" : joined
    }

    /// Why the card can't be written now, or nil. The Amiga and the C64 always allow it, and an Acorn whose core shares
    /// the card; not the Atom, which a write restarts.
    static func writeBlock(_ now: Now) -> String? {
        guard let running = now.running else { return now.error ?? "the board doesn't say which machine runs" }
        if !acorn.contains(running) { return nil }
        if running == "atom" { return "atom" }
        if !now.shares { return "acorn" }
        return nil
    }
}

/// One job on the board at a time (a Play, a switch, a save), in the order asked, as Kotlin's Mutex. While one runs the phone
/// doesn't go to sleep, and a phone locked by hand gives it some more time: cut off half-way, the start commands stay unfinished.
@MainActor
@Observable
final class JobLock {
    private(set) var isLocked = false {
        didSet { if isLocked != oldValue { KeepAwake.finishing(ObjectIdentifier(self), isLocked) } }
    }
    @ObservationIgnored private var waiters: [CheckedContinuation<Void, Never>] = []

    func lock() async {
        if !isLocked { isLocked = true; return }
        await withCheckedContinuation { waiters.append($0) }
    }

    func tryLock() -> Bool {
        if isLocked { return false }
        isLocked = true
        return true
    }

    func unlock() {
        if waiters.isEmpty { isLocked = false } else { waiters.removeFirst().resume() }
    }
}

/// What runs on one board, and changing it. Each launcher asks: another one may have changed it meanwhile.
@MainActor
@Observable
final class Board {
    typealias Send = ([String], ((CommandReply) -> Bool)?) async -> BatchResult

    @ObservationIgnored private let send: Send
    @ObservationIgnored private let tryBluetoothAgain: () -> Void

    private(set) var now: Cores.Now?
    /// What a Play or a switch is doing, for the page.
    var step: String?
    /// One Play, switch or save at a time.
    let job = JobLock()
    /// The title whose controls the Pico has.
    var live: String?
    var running: String? { now?.running }

    /// How long a switch may take, and its waits (shorter in the tests).
    @ObservationIgnored var switchTime: TimeInterval = 75
    @ObservationIgnored var firstWait: Duration = .seconds(3)
    @ObservationIgnored var pollEvery: Duration = .seconds(1)
    @ObservationIgnored var settle: Duration = .seconds(3)

    init(send: @escaping Send, tryBluetoothAgain: @escaping () -> Void = {}) {
        self.send = send
        self.tryBluetoothAgain = tryBluetoothAgain
    }

    convenience init(connector: PicoConnector, systemID: UUID) {
        self.init(send: { commands, stopWhen in
            await connector.run(systemID: systemID, commands: commands, mode: .auto, stopWhen: stopWhen).result
        }, tryBluetoothAgain: { connector.tryBluetoothAgain(systemID) })
    }

    func run(_ commands: [String], stopWhen: ((CommandReply) -> Bool)? = nil) async -> BatchResult {
        await send(commands, stopWhen)
    }

    func learn(_ n: Cores.Now) { now = n }

    @discardableResult
    func refresh() async -> Cores.Now {
        let r = await run(["machine"])
        let reply = r.replies.first
        let n = reply.map { Cores.parse($0.lines) }
            ?? Cores.Now(running: nil, shares: false, onlyAmiga: false, error: r.failure?.description ?? "No answer from the board.")
        if reply != nil || now == nil { now = n }
        return n
    }

    /// Changes to `machine` and waits until the Pico, which restarts with it, says it runs. False: it did already.
    /// Throws `StepsError` with the reason when it doesn't.
    @discardableResult
    func switchTo(_ machine: String, say: (String) -> Void) async throws -> Bool {
        let before = await refresh()
        if before.running == machine { return false }
        if before.running == nil { throw StepsError.refused(before.error ?? "No answer from the board.") }
        if before.onlyAmiga { throw StepsError.refused("This board has only an Amiga.") }
        say("Changing to the \(Cores.name(machine)): about 15 seconds")
        live = nil
        let r = await run(["machine \(machine)"])
        let answer = r.replies.first?.lines.joined(separator: " ")
        if let answer, !answer.contains("OK: switching") { throw StepsError.refused(answer) }
        // no answer: it restarts at once, sometimes before its answer is out; but never sent is a failure
        if answer == nil, !r.sentAny { throw StepsError.refused(r.failure?.description ?? "No answer from the board.") }
        now = nil
        try? await Task.sleep(for: firstWait)
        let end = Date().addingTimeInterval(switchTime)
        var last = "no answer"
        while Date() < end {
            tryBluetoothAgain()
            let n = await refresh()
            if n.running == machine {
                // The Pico may restart once more when it notices the new core's cold start, and cut off what comes next
                // (Nigel-1, 2026-12-24: the link dropped at the first question after a change). So it has to say it twice.
                try? await Task.sleep(for: settle)
                tryBluetoothAgain()
                let again = await refresh()
                if again.running == machine {
                    tryBluetoothAgain()
                    return true
                }
                last = again.error ?? last
                continue
            }
            last = n.running.map { "the \(Cores.name($0)) is running" } ?? n.error ?? last
            try? await Task.sleep(for: pollEvery)
        }
        throw StepsError.refused("The \(Cores.name(machine)) did not start: \(last)")
    }

    /// One job on the board; its outcome as a log (Android's AcornPlay.act).
    func act(_ work: (inout StepLog) async throws -> Void) async -> StepLog {
        var log = StepLog()
        if job.isLocked { step = "Waiting for the last job to finish" }
        await job.lock()
        defer {
            step = nil
            job.unlock()
        }
        do {
            try await work(&log)
        } catch {
            log.ok = false
            log.lines.append("\(error)")
        }
        return log
    }
}
