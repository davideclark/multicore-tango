import SwiftUI

/* The C64's pages: its games, one game, Add game (Android's ui/C64Screen.kt). The card's C64 folder is the list. */

/// The job a page has on the board. Its work runs on its own: leaving the page doesn't cut it off.
@MainActor
@Observable
final class C64Jobs {
    private(set) var running: String?
    private(set) var last: (name: String, log: StepLog)?
    @ObservationIgnored private let session: SystemSession
    private var board: Board { session.board }

    init(_ session: SystemSession) { self.session = session }

    private func start(_ name: String, done: @escaping @MainActor () -> Void = {},
                       _ work: @escaping @MainActor (inout StepLog) async throws -> Void) {
        if running != nil { return }
        running = name
        last = nil
        Task { @MainActor in
            let log = await board.act(work)
            last = (name, log)
            running = nil
            if log.ok { done() }
        }
    }

    private func toC64(_ log: inout StepLog) async throws {
        // the Atom restarts with this anyway: what waits for the card goes there first
        let changes = session.acornChanges
        if !changes.pending.isEmpty, !(await changes.flush(force: true)) { log.lines.append("not saved yet: \(changes.why)") }
        var said = [String]()
        let changed = try await board.switchTo("c64") { board.step = $0; said.append($0) }
        log.lines += said
        if changed { try? await Task.sleep(for: .milliseconds(C64Games.bootMs)) }
    }

    func play(_ file: String) {
        start("Play \(C64Games.base(file))") { [self] log in
            try await toC64(&log)
            board.step = "Starting \(file)"
            try await AcornPlay.send(board, "c64", C64Games.playCommands(file), &log)
            if C64Games.kind(file) == "Disk" { log.lines.append("loading; it starts by itself") }
        }
    }

    func restart() {
        start("Restart the C64") { [self] log in
            if !(try await board.switchTo("c64") { board.step = $0 }) { try await AcornPlay.send(board, "c64", ["eject 1"], &log) }
        }
    }

    /// With files on the card. A machine that a write would restart gives way to the C64 first.
    private func edit(_ name: String, done: @escaping @MainActor () -> Void = {},
                      _ work: @escaping @MainActor (C64Editor, inout StepLog) async throws -> Void) {
        start(name, done: done) { [self] log in
            switch Cores.writeBlock(await board.refresh()) {
            case nil: break
            case "atom", "acorn": try await toC64(&log)
            case let block?: throw StepsError.refused(block)
            }
            guard let host = session.wifiHost else { throw StepsError.refused("This needs WiFi: the board has no WiFi address yet.") }
            var problem: Error?
            await KeepAwake.during {
                let f = FTPClient(host: host)
                do {
                    try await f.connect()
                    try await work(C64Editor(card: FTPCard(f)) { [board] in board.step = $0 }, &log)
                } catch { problem = error }
                f.close()
                await session.c64.refresh(host: host)
            }
            if let problem { throw problem }
        }
    }

    func add(_ wanted: [(C64Games.Found, String)], done: @escaping @MainActor () -> Void) {
        edit("Add game", done: done) { e, _ in try await e.add(wanted) }
    }

    func remove(_ g: C64Game) {
        edit("Remove \(g.title)") { [self] e, log in
            // a file in a drive can't be moved
            guard let lines = await board.run(["drives"]).replies.first?.lines else { throw StepsError.refused("No answer from the board.") }
            let mine = Set(g.files.map { "\(C64Games.folder)/\($0)".lowercased() })
            for (drive, path) in TitleListWriter.parseDrives(lines).sorted(by: { $0.key < $1.key }) where mine.contains(path.lowercased()) {
                guard let m = board.running else { throw StepsError.refused("No answer from the board.") }
                try await AcornPlay.send(board, m, ["eject \(drive)"], &log)
            }
            try await e.remove(g.files)
        }
    }

    func original(_ g: C64Game) { edit("Original picture") { e, _ in try await e.original(g.title) } }

    func picture(_ g: C64Game, _ data: Data?) {
        edit(data == nil ? "Remove the picture" : "Change the picture") { e, _ in
            try await e.picture(g.title, try data.map { try C64Library.webp(Pictures.load($0)) })
        }
    }
}

private struct C64JobView: View {
    @Environment(PicoConnector.self) private var connector
    let session: SystemSession
    let jobs: C64Jobs

    var body: some View {
        if let r = jobs.running { BusyLine(text: session.board.step ?? connector.activity ?? r) }
        if let last = jobs.last { ResultView(action: last.name, log: last.log) }
    }
}

private struct KeepC64Fresh: ViewModifier {
    @Environment(PicoConnector.self) private var connector
    let session: SystemSession
    let jobs: C64Jobs

    func body(content: Content) -> some View {
        content.task(id: session.systemID) {
            if session.wifiHost == nil { _ = await connector.run(systemID: session.systemID, commands: ["name", "wifi status"]) }
            await session.board.refresh()
            while !Task.isCancelled {
                // not beside a job: loading a game uses the card and the radio too; and not in this page's task, which
                // leaving the page cuts off
                if jobs.running == nil, !session.board.job.isLocked, session.mayRead, let host = session.wifiHost {
                    await Task { await session.c64.refresh(host: host) }.value
                }
                try? await Task.sleep(for: .seconds(15))
            }
        }
    }
}

private struct C64Picture: View {
    let library: C64Library
    let game: C64Game

    var body: some View {
        Theme.rgb(0x3B, 0x2A, 0x78)
            .aspectRatio(1.6, contentMode: .fit)
            .overlay {
                if let i = library.image(game.picture) {
                    Image(uiImage: i).resizable().interpolation(.medium).scaledToFit()
                } else {
                    Text(game.title).fontWeight(.bold).foregroundStyle(Theme.rgb(0xB8, 0xA8, 0xFF)).lineLimit(3).padding(8)
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 10))
            .overlay(RoundedRectangle(cornerRadius: 10).stroke(Theme.button, lineWidth: 1))
    }
}

struct C64HomeView: View {
    let systemID: UUID
    @State private var session: SystemSession
    @State private var jobs: C64Jobs
    @State private var query = ""

    init(systemID: UUID) {
        self.systemID = systemID
        let s = SystemSession.of(systemID)
        _session = State(initialValue: s)
        _jobs = State(initialValue: C64Jobs(s))
    }

    var body: some View {
        let library = session.c64
        let q = query.trimmingCharacters(in: .whitespaces)
        let shown = library.games.filter { q.isEmpty || $0.title.localizedCaseInsensitiveContains(q) }
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                if let f = library.fetching { BusyLine(text: f) }
                if let e = library.error { Text(e).font(.caption).foregroundStyle(Theme.warn) }
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 150), spacing: 12, alignment: .top)], spacing: 14) {
                    ForEach(shown, id: \.key) { g in
                        NavigationLink(value: BoardPage.c64Title(systemID, g.key)) {
                            VStack(alignment: .leading, spacing: 4) {
                                C64Picture(library: library, game: g)
                                Text(g.title).font(.subheadline.weight(.semibold)).foregroundStyle(Theme.text).lineLimit(1)
                                Text(Self.kinds(g)).font(.caption2).foregroundStyle(Theme.dim)
                            }
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                    }
                }
                if shown.isEmpty { empty(library, q) }
                machinePanel
            }
            .padding(12)
        }
        .amigaPage("Commodore 64")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Text("\(library.games.count) games").font(.caption).foregroundStyle(Theme.dim)
            }
        }
        .searchable(text: $query, prompt: "Search games")
        .modifier(KeepC64Fresh(session: session, jobs: jobs))
    }

    /// "Cartridge · Disk"
    private static func kinds(_ g: C64Game) -> String {
        g.files.map(C64Games.kind).reduce(into: [String]()) { if !$0.contains($1) { $0.append($1) } }.joined(separator: " · ")
    }

    @ViewBuilder
    private func empty(_ library: C64Library, _ q: String) -> some View {
        if !library.looked, library.error == nil {
            BusyLine(text: session.mayRead ? "Reading the card..."
                     : "The \(Cores.name(session.board.running)) is running: the list comes with the next change of machine")
        } else {
            Text(q.isEmpty ? "No games yet: Add game takes a .crt, .d64, .g64, .prg or .zip file." : "Nothing matches.")
                .font(.caption).foregroundStyle(Theme.dim)
        }
    }

    private var machinePanel: some View {
        Panel(title: "Machine") {
            let board = session.board
            Text(board.running.map { $0 == "c64" ? "The Commodore 64 is running."
                : "Running now: \(Cores.name($0)). Play changes to the Commodore 64 by itself." } ?? board.now?.error ?? "Asking the board...")
                .font(.caption).foregroundStyle(Theme.dim)
            FlowRow {
                NavigationLink("Add game", value: BoardPage.c64Add(systemID))
                Button(board.running == "c64" ? "Restart the C64" : "Start the C64") { jobs.restart() }.disabled(jobs.running != nil)
            }
            .buttonStyle(.amigaCompact)
            C64JobView(session: session, jobs: jobs)
        }
    }
}

struct C64TitleView: View {
    let key: String
    @State private var session: SystemSession
    @State private var jobs: C64Jobs
    @State private var seen: C64Game?
    @State private var notice: String?

    init(systemID: UUID, key: String) {
        self.key = key
        let s = SystemSession.of(systemID)
        _session = State(initialValue: s)
        _jobs = State(initialValue: C64Jobs(s))
        _seen = State(initialValue: s.c64.games.first { $0.key == key })
    }

    var body: some View {
        let now = session.c64.games.first { $0.key == key }
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                if now == nil { Text("This game is no longer on the card.").foregroundStyle(Theme.warn) }
                if let g = now ?? seen {
                    C64Picture(library: session.c64, game: g)
                    ForEach(Array(g.files.enumerated()), id: \.element) { i, f in
                        Button { jobs.play(f) } label: {
                            Text(i == 0 ? "▶ Play" : "Play the \(C64Games.kind(f).lowercased())").frame(maxWidth: .infinity)
                        }
                        .buttonStyle(AmigaButtonStyle(primary: i == 0))
                    }
                    .disabled(now == nil || jobs.running != nil)
                    C64JobView(session: session, jobs: jobs)
                    Text(g.files.joined(separator: "\n")).font(.caption).foregroundStyle(Theme.dim)
                    PictureButtons(has: g.picture != nil, original: g.original != nil, problem: $notice,
                                   change: { jobs.picture(g, $0) }, remove: { jobs.picture(g, nil) }, restore: { jobs.original(g) },
                                   more: ("Remove game", { jobs.remove(g) }))
                        .disabled(now == nil || jobs.running != nil)
                    Text("A removed game is kept on the card, in \(C64Games.removed).").font(.caption).foregroundStyle(Theme.dim)
                }
            }
            .padding(16)
        }
        .amigaPage((now ?? seen)?.title ?? "Game")
        .navigationBarTitleDisplayMode(.inline)
        .notice($notice)
        .onChange(of: now) { if let now { seen = now } }
        .modifier(KeepC64Fresh(session: session, jobs: jobs))
    }
}

struct C64AddView: View {
    let systemID: UUID
    @State private var session: SystemSession
    @State private var jobs: C64Jobs
    @State private var picking = false
    @State private var file = ""
    @State private var found: [Row] = []
    @State private var problem: String?
    @State private var looking = false
    @State private var added: [String] = []

    private struct Row { var game: C64Games.Found; var title: String; var ticked: Bool }

    init(systemID: UUID) {
        self.systemID = systemID
        let s = SystemSession.of(systemID)
        _session = State(initialValue: s)
        _jobs = State(initialValue: C64Jobs(s))
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                Text("Choose a file on this phone: .crt, .d64, .g64, .prg, or a .zip with them in it.").foregroundStyle(Theme.text)
                Button(found.isEmpty ? "Choose a file" : "Choose another file") { picking = true }
                    .buttonStyle(.amiga).disabled(jobs.running != nil || looking)
                if looking { BusyLine(text: "Looking into it") }
                if let problem { Text(problem).font(.caption).foregroundStyle(Theme.warn) }
                if !found.isEmpty { choice }
                C64JobView(session: session, jobs: jobs)
                ForEach(session.c64.games.filter { added.contains($0.key) }, id: \.key) { g in
                    NavigationLink(value: BoardPage.c64Title(systemID, g.key)) { Text("Open \(g.title)").frame(maxWidth: .infinity) }
                        .buttonStyle(.amiga)
                }
            }
            .padding(16)
        }
        .amigaPage("Add game")
        .navigationBarTitleDisplayMode(.inline)
        .fileImporter(isPresented: $picking, allowedContentTypes: [.data]) { choose($0) }
        .task { await session.board.refresh() }
    }

    @ViewBuilder
    private var choice: some View {
        Text(file).fontWeight(.semibold).foregroundStyle(Theme.text)
        ForEach(found.indices, id: \.self) { i in
            let f = found[i].game
            HStack(alignment: .top, spacing: 10) {
                Button { found[i].ticked.toggle() } label: {
                    Image(systemName: found[i].ticked ? "checkmark.square.fill" : "square").font(.title2)
                        .foregroundStyle(found[i].ticked ? Theme.accent : Theme.dim)
                }
                .accessibilityLabel(found[i].ticked ? "Don't add \(found[i].title)" : "Add \(found[i].title)")
                VStack(alignment: .leading, spacing: 4) {
                    TextField("Name", text: Binding(get: { found[i].title }, set: { found[i].title = String($0.prefix(60)) }))
                        .textFieldStyle(.roundedBorder).autocorrectionDisabled()
                    Text("\(C64Games.kinds[f.ext] ?? "?"), \((f.data.count + 1023) / 1024) KB: \(f.from)").font(.caption).foregroundStyle(Theme.dim)
                    if !f.problem.isEmpty { Text("Can't be used: \(f.problem)").font(.caption).foregroundStyle(Theme.warn) }
                }
            }
            .disabled(!f.problem.isEmpty)
        }
        Text("The same name for a cartridge and a disk makes them one game."
             + (session.board.running == "atom" ? " This changes the board from the Atom to the Commodore 64." : ""))
            .font(.caption).foregroundStyle(Theme.dim)
        Button {
            let w = found.filter(\.ticked).map { ($0.game, $0.title) }
            added = []
            jobs.add(w) {
                added = w.map { C64Games.key(C64Games.tidy($0.1)) }
                found = []
            }
        } label: { Text("Add").frame(maxWidth: .infinity) }
            .buttonStyle(.amigaPrimary)
            .disabled(jobs.running != nil || !found.contains(where: \.ticked))
    }

    private func choose(_ result: Result<URL, Error>) {
        problem = nil
        found = []
        added = []
        guard case .success(let url) = result else { problem = "the file could not be opened"; return }
        looking = true
        Task {
            defer { looking = false }
            do {
                let all = try await Task.detached {
                    try C64Games.look(url.lastPathComponent, try PickedFile.read(url, most: C64Games.mostIn))
                }.value
                file = url.lastPathComponent
                found = all.map { Row(game: $0, title: $0.title, ticked: $0.problem.isEmpty) }
            } catch { problem = "\(error)" }
        }
    }
}

/// A file the user chose, not larger than it can be.
enum PickedFile {
    struct Problem: Error, CustomStringConvertible { var description: String }
    static func read(_ url: URL, most: Int) throws -> Data {
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        if let n = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize, n > most {
            throw Problem(description: most >= 1 << 20 ? "larger than \(most >> 20) MB" : "\(url.lastPathComponent): \(n) bytes, more than a disk image can be")
        }
        guard let d = try? Data(contentsOf: url) else { throw Problem(description: "the file could not be read") }
        return d
    }
}
