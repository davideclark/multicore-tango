import SwiftUI

/// Runs `version`, `name` and `wifi status` on one system over the chosen link and shows each reply with its time.
/// "Repeat 10" runs the batch ten times in a row, to see how the link behaves while a screen or the PC launcher is busy
/// with the same Pico.
struct SessionView: View {
    @Environment(SystemStore.self) private var store
    @Environment(PicoConnector.self) private var connector
    let systemID: UUID
    /// The title list's machines (system.json), for the test Play.
    var machines: [String: [String: Int]] = [:]

    @State private var mode: LinkMode = .auto
    @State private var outcome: PicoConnector.Outcome?
    @State private var totalTime: TimeInterval?
    @State private var running = false
    @State private var repeatLog: [RepeatRow] = []
    @State private var playLog: StepLog?
    @State private var playTime: TimeInterval?

    /// Step 3's fixed title (games/1534 in web/esp32-ids.json; the disk checked with `ls Games/P` on Amiga-1).
    static let testTitle = PlayTitle(title: "Pang", section: "games", entry: 1534, disks: ["Games/P/Pang.adf"])

    static let commands = ["version", "name", "wifi status"]

    struct RepeatRow: Identifiable {
        let id = UUID()
        let n: Int
        let ok: Bool
        let link: LinkKind?
        let time: TimeInterval
        let note: String
    }

    var body: some View {
        let system = store.system(systemID)
        List {
            Section {
                Picker("Link", selection: $mode) {
                    ForEach(LinkMode.allCases) { Text($0.rawValue).tag($0) }
                }
                .pickerStyle(.segmented)
                .disabled(running)
                if let system {
                    LabeledContent("WiFi", value: system.telnetHosts.joined(separator: ", ").ifEmpty("not known yet"))
                }
                NavigationLink("Title list (sync over WiFi)") { TitleListView(session: SystemSession.of(systemID)) }
                HStack {
                    Button("Run") { Task { await runOnce() } }
                    Spacer()
                    Button("Repeat 10") { Task { await runRepeated(10) } }
                }
                .buttonStyle(.bordered)
                .disabled(running)
                if running {
                    HStack(spacing: 12) {
                        ProgressView()
                        Text(connector.activity ?? "Working...").foregroundStyle(.secondary)
                    }
                }
            }

            Section {
                Button("Play \(Self.testTitle.title)") { Task { await play() } }
                    .disabled(running)
                if let playLog {
                    Label(playLog.ok ? "Started" : "Failed",
                          systemImage: playLog.ok ? "checkmark.circle" : "xmark.octagon")
                        .foregroundStyle(playLog.ok ? .green : .red)
                    if playLog.releaseUncertain {
                        Text("The Amiga may still be held in reset.").foregroundStyle(.red)
                    }
                    if let playTime { LabeledContent("Took", value: Self.ms(playTime)) }
                    ReplyText(lines: playLog.lines)
                }
            } header: {
                Text("Play test (fixed title)")
            } footer: {
                Text("Changes the Amiga: holds it in reset, sets the machine (\(Self.testTitle.profileName(override: nil))), mounts \(Self.testTitle.disks.joined(separator: ", ")), ejects the other floppy, releases.")
            }

            if !repeatLog.isEmpty {
                Section {
                    ForEach(repeatLog) { r in
                        HStack {
                            Text("\(r.n)").monospacedDigit().frame(width: 24, alignment: .trailing)
                            Image(systemName: r.ok ? "checkmark.circle" : "xmark.circle")
                                .foregroundStyle(r.ok ? .green : .red)
                            Text(r.link?.rawValue ?? "-").frame(width: 80, alignment: .leading)
                            Text(SessionView.ms(r.time)).monospacedDigit()
                            Spacer()
                            Text(r.note).font(.caption).foregroundStyle(.secondary).lineLimit(2)
                        }
                        .font(.footnote)
                    }
                } header: {
                    Text(repeatSummary)
                }
            }

            if let outcome {
                let result = outcome.result
                Section("Last run") {
                    LabeledContent("Link", value: result.link.map { "\($0.rawValue) (\(result.target ?? "?"))" } ?? "-")
                    if let t = result.connectTime { LabeledContent("Connect", value: Self.ms(t)) }
                    if let totalTime { LabeledContent("Whole batch", value: Self.ms(totalTime)) }
                    ForEach(Array(outcome.attempts.enumerated()), id: \.offset) { _, a in
                        Text(a).font(.caption).foregroundStyle(.secondary)
                    }
                }
                if let failure = result.failure {
                    Section("Problem") {
                        Text(failure.description).foregroundStyle(.red)
                    }
                }
                if !result.banner.isEmpty {
                    Section("Banner") { ReplyText(lines: result.banner) }
                }
                ForEach(result.replies) { reply in
                    Section {
                        ReplyText(lines: reply.lines)
                    } header: {
                        HStack {
                            Text("> \(reply.command)").textCase(nil).monospaced()
                            Spacer()
                            Text(Self.ms(reply.elapsed)).monospacedDigit()
                        }
                    }
                }
            }
        }
        .amigaPage("Link test")
        .navigationBarTitleDisplayMode(.inline)
        .task { if outcome == nil { await runOnce() } }
    }

    private var repeatSummary: String {
        let ok = repeatLog.filter(\.ok)
        let times = ok.map(\.time).sorted()
        guard !times.isEmpty else { return "Repeat: \(ok.count)/\(repeatLog.count) ok" }
        return "Repeat: \(ok.count)/\(repeatLog.count) ok, min \(Self.ms(times.first!)), " +
            "median \(Self.ms(times[times.count / 2])), max \(Self.ms(times.last!))"
    }

    private func play() async {
        running = true
        playLog = nil
        let t = Date()
        playLog = await Steps.play(Self.testTitle, on: ConnectorShell(connector: connector, systemID: systemID, mode: mode),
                                   machines: machines)
        playTime = Date().timeIntervalSince(t)
        running = false
    }

    private func runOnce() async {
        running = true
        repeatLog = []
        let t = Date()
        outcome = await connector.run(systemID: systemID, commands: Self.commands, mode: mode)
        totalTime = Date().timeIntervalSince(t)
        running = false
    }

    private func runRepeated(_ n: Int) async {
        running = true
        repeatLog = []
        for i in 1...n {
            let t = Date()
            let o = await connector.run(systemID: systemID, commands: Self.commands, mode: mode)
            let dt = Date().timeIntervalSince(t)
            outcome = o
            totalTime = dt
            let note = o.result.failure?.description ?? (o.attempts.count > 1 ? o.attempts.dropLast().joined(separator: "; ") : "")
            repeatLog.append(RepeatRow(n: i, ok: o.result.failure == nil, link: o.result.link, time: dt, note: note))
            // A failure after a command was sent stops the run: nothing is resent.
            if o.result.failure != nil, o.result.sentAny { break }
        }
        running = false
    }

    static func ms(_ t: TimeInterval) -> String { "\(Int((t * 1000).rounded())) ms" }
}

struct ReplyText: View {
    let lines: [String]

    var body: some View {
        Text(lines.isEmpty ? "(no output)" : lines.joined(separator: "\n"))
            .font(.footnote.monospaced())
            .textSelection(.enabled)
    }
}

private extension String {
    func ifEmpty(_ other: String) -> String { isEmpty ? other : self }
}
