import SwiftUI

/// The job a page has on the board, and its outcome (Android's AcornJobs). Its work runs on its own, never in the page's
/// task: leaving the page doesn't cut it off half-way.
@MainActor
@Observable
final class AcornJobs {
    private(set) var running: String?
    private(set) var last: (name: String, log: StepLog)?
    @ObservationIgnored private let session: SystemSession

    init(_ session: SystemSession) { self.session = session }

    private var board: Board { session.board }
    private var changes: AcornChanges { session.acornChanges }

    private func start(_ name: String, _ work: @escaping @MainActor () async -> StepLog) {
        if running != nil { return }
        running = name
        last = nil
        Task { @MainActor in
            let log = await work()
            last = (name, log)
            running = nil
        }
    }

    private func system() throws -> AcornSystem {
        guard let s = session.acornLibrary.acornSystem else { throw StepsError.refused("The Acorn list isn't on this phone yet.") }
        return s
    }

    private func failed(_ error: Error) -> StepLog { StepLog(ok: false, lines: ["\(error)"]) }

    /// The Pico keeps a machine that a save restarts in reset until 4 s after its last use of the card, then reads the
    /// lists again (0.4 s) and lets it go.
    private static let heldAfterSave: Duration = .seconds(6)

    /// What waits goes to the card first: the machine is about to restart anyway. `machine` is what gets the keys next: if
    /// the save restarts just that one, they would be lost until it is let go.
    private func saveFirst(_ log: inout StepLog, _ machine: String) async {
        if changes.pending.isEmpty { return }
        board.step = "Saving to the card"
        if !(await changes.flush(force: true)) { log.lines.append("not saved yet: \(changes.why)") }
        if let now = board.now, now.running == machine, Cores.writeBlock(now) != nil {
            board.step = "Saved: the \(Cores.name(machine)) restarts, a few seconds"
            try? await Task.sleep(for: Self.heldAfterSave)
        }
    }

    func play(_ name: String, _ t: CatalogTitle, machine: String, _ what: AcornPlay.Start) {
        start(name) { [self] in
            do {
                return await AcornPlay.play(board, try system(), machine, what, AcornPlay.controls(t.record ?? .object([])),
                                            id: AcornTitles.id(t)) { await saveFirst(&$0, machine) }
            } catch { return failed(error) }
        }
    }

    /// On the machine that runs if it has joysticks (Beeb, Master), else on the Beeb.
    func testJoystick() {
        start("Test joystick") { [self] in
            do {
                let sys = try system()
                let machine = await board.refresh().running == "master" ? "master" : "beeb"
                return await AcornPlay.play(board, sys, machine, AcornPlay.joystickTest, [:], id: "joystick test") { await saveFirst(&$0, machine) }
            } catch { return failed(error) }
        }
    }

    func switchTo(_ machine: String) {
        start("Start the \(Cores.name(machine))") { [self] in
            await board.act { log in
                await saveFirst(&log, machine)
                let changed = try await board.switchTo(machine) { board.step = $0 }
                log.lines.append(changed ? "running: \(Cores.name(machine))" : "it runs already")
            }
        }
    }

    /// The Acorn that runs now, or why there is none.
    private func runningAcorn() async throws -> String {
        let now = await board.refresh()
        guard let m = now.running else { throw StepsError.refused(now.error ?? "No answer from the board.") }
        guard Cores.acorn.contains(m) else { throw StepsError.refused("The \(Cores.name(m)) is running, not an Acorn.") }
        return m
    }

    /// Break, or back to the machine's start message.
    func reset(full: Bool) {
        start(full ? "Reset" : "Break") { [self] in
            await board.act { log in
                let m = try await runningAcorn()
                let sys = try system()
                guard let x = sys.machines[m] else { throw StepsError.refused("The list's system.json has no machine called \(m).") }
                try await AcornPlay.send(board, m, full ? Array(AcornPlay.reset(sys, x, full: false).dropLast()) : AcornPlay.breakKey, &log)
            }
        }
    }

    /// Something with files on the card. `restarts`: it restarts a running Acorn anyway, so the Atom is no reason to wait.
    func edit(_ name: String, restarts: Bool,
              _ work: @escaping @MainActor (AcornEditor, inout StepLog, @escaping (String) -> Void) async throws -> Void) {
        start(name) { [self] in
            await board.act { log in
                let now = await board.refresh()
                switch Cores.writeBlock(now) {
                case nil: break
                case "atom", "acorn":
                    if !restarts {
                        throw StepsError.refused("The \(Cores.name(now.running)) is running, and saving would restart it: change to another machine first.")
                    }
                case let block?: throw StepsError.refused(block)
                }
                guard let host = session.wifiHost else { throw StepsError.refused("This needs WiFi: the board has no WiFi address yet.") }
                if !changes.pending.isEmpty, !(await changes.flush(force: restarts)) {
                    throw StepsError.refused("Your earlier changes could not be saved first: \(changes.why)")
                }
                let editor = AcornEditor(board: board, host: host, library: session.acornLibrary, sync: session.acornSync)
                do {
                    try await work(editor, &log) { [board] in board.step = $0 }
                } catch {
                    await session.acornLibrary.reloadIfChanged()
                    throw error
                }
                await session.acornLibrary.reloadIfChanged()
            }
        }
    }

    func sendControls(_ t: CatalogTitle, quiet: Bool = false) {
        start(quiet ? "Controls" : "Send the controls") { [self] in
            await board.act { log in
                let m = try await runningAcorn()
                let commands = AcornPlay.controlCommands(try system(), AcornPlay.controls(t.record ?? .object([])))
                try await AcornPlay.send(board, m, ["padmap clear"] + commands, &log)
                board.live = AcornTitles.id(t)
            }
        }
    }
}

struct AcornJobView: View {
    @Environment(PicoConnector.self) private var connector
    let session: SystemSession
    let jobs: AcornJobs

    var body: some View {
        if let r = jobs.running { BusyLine(text: session.board.step ?? connector.activity ?? r) }
        if let last = jobs.last { ResultView(action: last.name, log: last.log) }
    }
}

/// While an Acorn page is open: the list checked, what waits saved, and changes shown (Android's KeepAcornFresh).
private struct KeepAcornFresh: ViewModifier {
    @Environment(SystemStore.self) private var store
    let session: SystemSession

    func body(content: Content) -> some View {
        let changes = session.acornChanges
        content
            .task(id: session.acornSync.version) { await session.acornLibrary.reloadIfChanged() }
            .task(id: session.acornSync.picturesGeneration) {
                session.acornLibrary.picturesArrived()
                await session.acornLibrary.reloadIfChanged()
            }
            .task(id: session.systemID) {
                while !Task.isCancelled {
                    // not beside a job: reading the card after a save keeps a stopped machine stopped for longer
                    if !session.board.job.isLocked, let host = store.system(session.systemID)?.telnetHosts.first {
                        session.acornSync.check(host: host)
                    }
                    try? await Task.sleep(for: .seconds(5))
                    if !Task.isCancelled, !changes.held { changes.saveSoon() }
                }
            }
            .notice(Binding(get: { changes.told }, set: { changes.told = $0 }))
    }
}

extension View {
    func keepAcornFresh(_ session: SystemSession) -> some View { modifier(KeepAcornFresh(session: session)) }

    /// A few words at the bottom of the page for some seconds (Android's toast).
    func notice(_ text: Binding<String?>) -> some View {
        overlay(alignment: .bottom) {
            if let t = text.wrappedValue {
                Text(t)
                    .font(.callout).foregroundStyle(Theme.text)
                    .padding(.horizontal, 14).padding(.vertical, 10)
                    .background(Theme.rowB, in: RoundedRectangle(cornerRadius: 12))
                    .overlay(RoundedRectangle(cornerRadius: 12).stroke(Theme.button, lineWidth: 1))
                    .padding(16)
                    .transition(.opacity)
                    .task(id: t) {
                        try? await Task.sleep(for: .seconds(4))
                        if !Task.isCancelled { withAnimation { text.wrappedValue = nil } }
                    }
            }
        }
    }
}

/// What the card doesn't have yet, with the reason.
struct UnsavedLine: View {
    let session: SystemSession

    var body: some View {
        let c = session.acornChanges
        let n = c.pending.count
        if n > 0 {
            VStack(alignment: .leading, spacing: 6) {
                Text("\(n) change\(n > 1 ? "s" : "") not on the card yet: "
                     + (c.held ? "saving restarts the \(Cores.name(session.board.running)), so it is done with the next Play"
                        : c.why.isEmpty ? "being saved" : "\(c.why). It is tried again."))
                    .font(.footnote).foregroundStyle(Theme.star)
                if c.held {
                    Button("Save now (restarts it)") {
                        Task { _ = await session.board.act { _ in await c.flush(force: true) } }
                    }
                    .buttonStyle(.amigaCompact)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(10)
            .overlay(RoundedRectangle(cornerRadius: 10).stroke(Theme.star, lineWidth: 1))
        }
    }
}
