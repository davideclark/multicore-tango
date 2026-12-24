import SwiftUI

/* The Acorn's pages, laid out as the Amiga's: home (tiles, search, the list, the machine) and a section's A-Z (Android's
 * ui/AcornScreens.kt). The title's page is in AcornTitleView. */

struct AcornHomeView: View {
    @Environment(SystemStore.self) private var store
    @Environment(PicoConnector.self) private var connector
    let systemID: UUID

    @State private var session: SystemSession
    @State private var jobs: AcornJobs
    @State private var query = ""

    private var library: Library { session.acornLibrary }
    private var sync: LibrarySync { session.acornSync }

    init(systemID: UUID) {
        self.systemID = systemID
        let s = SystemSession.of(systemID)
        _session = State(initialValue: s)
        _jobs = State(initialValue: AcornJobs(s))
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                UnsavedLine(session: session)
                if !query.isEmpty {
                    searchResults
                } else if let idx = library.index {
                    LazyVGrid(columns: [GridItem(.flexible(), spacing: 14), GridItem(.flexible(), spacing: 14)], spacing: 14) {
                        ForEach(Array(idx.sections.enumerated()), id: \.element.id) { i, s in
                            NavigationLink(value: BoardPage.acornSection(systemID, s)) {
                                SectionTile(index: i, section: s, count: library.titles(s.id).count)
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }
                // one place for the button and the progress, right under the tiles, as on the Amiga's page
                listPanel
                machinePanel
            }
            .padding(16)
        }
        .amigaPage("Acorn")
        .navigationBarTitleDisplayMode(.inline)
        .searchable(text: $query, prompt: "Search all titles")
        .keepAcornFresh(session)
        .task {
            await library.reloadIfChanged()
            if store.system(systemID)?.telnetHosts.first == nil {
                _ = await connector.run(systemID: systemID, commands: ["name", "wifi status"])
            }
            await session.board.refresh()
            // not in this page's task: leaving the page must not cut a download off
            if let host = store.system(systemID)?.telnetHosts.first { Task { await sync.sync(host: host) } }
            try? await session.acornChanges.readFavourites()
        }
    }

    @ViewBuilder
    private var searchResults: some View {
        let hits = library.search(query)
        let favs = session.acornChanges.favourites
        Text("\(hits.count) found").font(.subheadline.weight(.semibold)).foregroundStyle(Theme.dim)
        LazyVStack(spacing: 0) {
            ForEach(Array(hits.prefix(200).enumerated()), id: \.element.id) { i, t in
                NavigationLink(value: BoardPage.acornTitle(systemID, t)) {
                    TitleRow(title: withPlace(t), library: library, fav: favs.contains(AcornTitles.id(t)))
                        .padding(.horizontal, 10).padding(.vertical, 8)
                        .background(i.isMultiple(of: 2) ? Theme.rowA : Theme.rowB)
                }
                .buttonStyle(.plain)
            }
        }
        .clipShape(RoundedRectangle(cornerRadius: 12))
    }

    /// The row's second line: its section and publisher.
    private func withPlace(_ t: CatalogTitle) -> CatalogTitle {
        var r = t
        r.year = nil
        r.developer = [library.index?.sections.first { $0.id == t.section }?.name, t.publisher].compactMap { $0 }.joined(separator: " · ")
        return r
    }

    private var listPanel: some View {
        Panel(title: "Title list") {
            // ticks once a second while a sync runs, for the time left and the retry countdown
            TimelineView(.periodic(from: .now, by: 1)) { _ in SyncStatusView(sync: sync) }
            let host = store.system(systemID)?.telnetHosts.first
            HStack(spacing: 8) {
                if sync.isActive {
                    Button("Stop") { sync.stop() }
                } else {
                    Button(sync.actionLabel) {
                        guard let host else { return }
                        Task { await sync.sync(host: host) }
                    }
                    .disabled(host == nil)
                    NavigationLink("Details", value: BoardPage.acornList(systemID))
                    NavigationLink("Add disk", value: BoardPage.acornAddDisk(systemID))
                }
            }
            .buttonStyle(.amigaCompact)
            if !library.acornAdding.isEmpty {
                Text("Adding a disk was cut off, or another launcher is adding one: see Add disk.").font(.caption).foregroundStyle(Theme.star)
            }
            if let e = library.error { Text(e).foregroundStyle(Theme.warn) }
        }
    }

    private var machinePanel: some View {
        Panel(title: "Machine") {
            let board = session.board
            FlowRow {
                ForEach(Cores.acorn, id: \.self) { m in
                    Button(Cores.name(m)) { jobs.switchTo(m) }
                        .buttonStyle(AmigaButtonStyle(on: board.running == m, compact: true))
                }
            }
            .disabled(jobs.running != nil)
            Text(board.running.map { "Running now: \(Cores.name($0)). Play changes to the game's machine by itself." }
                 ?? board.now?.error ?? "Asking the board...")
                .font(.caption).foregroundStyle(Theme.dim)
            FlowRow {
                Button("Break") { jobs.reset(full: false) }
                Button("Reset") { jobs.reset(full: true) }
                Button("Test joystick") { jobs.testJoystick() }
            }
            .buttonStyle(.amigaCompact)
            .disabled(jobs.running != nil)
            Text("Test joystick shows on the BBC Micro's or Master's screen what it sees: fire, left/right (255 to 0) and up/down (255 to 0), about 128 in the middle.")
                .font(.caption).foregroundStyle(Theme.dim)
            AcornJobView(session: session, jobs: jobs)
        }
    }
}

/// One section: A-Z, search, and the star and the tick as filters over the letters.
struct AcornSectionView: View {
    let systemID: UUID
    let section: CatalogIndex.Section

    @State private var session: SystemSession
    @State private var query = ""

    init(systemID: UUID, section: CatalogIndex.Section) {
        self.systemID = systemID
        self.section = section
        _session = State(initialValue: SystemSession.of(systemID))
    }

    /// Kept in the session: leaving the list and coming back shows it as it was.
    private var choice: SystemSession.ListChoice {
        get { session.listChoices[section.id] ?? .init() }
        nonmutating set { session.listChoices[section.id] = newValue }
    }

    var body: some View {
        let library = session.acornLibrary
        let changes = session.acornChanges
        let favs = changes.favourites
        let mine = Dictionary(changes.pending.filter { $0.field == "tested" }.map { ($0.id, $0.value != nil) }) { $1 }
        let tested = { (t: CatalogTitle) in mine[AcornTitles.id(t)] ?? (t.acorn?.tested?.isEmpty == false) }
        let titles = library.titles(section.id).filter {
            (!choice.favOnly || favs.contains(AcornTitles.id($0))) && (!choice.testedOnly || tested($0))
        }
        let letters = Self.letters(titles)
        let shownLetter = choice.letter.flatMap { letters.contains($0) ? $0 : nil } ?? (letters.contains("A") ? "A" : letters.first)
        let key = TitleSearch.key(query)
        let shown = key.isEmpty ? titles.filter { $0.folder == shownLetter }
            : titles.filter {
                TitleSearch.matches($0.title, queryKey: key)
                    || section.id == "disks" && $0.entry.map(String.init) == query.trimmingCharacters(in: .whitespaces)
            }
        VStack(spacing: 0) {
            if letters.count > 1, key.isEmpty { letterBar(letters, shownLetter) }
            ScrollView {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 150), spacing: 12, alignment: .top)], spacing: 14) {
                    ForEach(shown) { t in
                        NavigationLink(value: BoardPage.acornTitle(systemID, t)) {
                            VStack(alignment: .leading, spacing: 2) {
                                CoverCell(title: t, library: library, aspect: 5 / 4, fav: favs.contains(AcornTitles.id(t)))
                                Text((tested(t) ? "✓ " : "") + (t.publisher ?? ""))
                                    .font(.caption2).foregroundStyle(tested(t) ? Theme.green : Theme.dim).lineLimit(1)
                            }
                        }
                        .buttonStyle(.plain)
                    }
                }
                .padding(12)
                if shown.isEmpty {
                    Text(!key.isEmpty ? "Nothing matches." : choice.favOnly || choice.testedOnly ? "None here yet." : "Nothing here yet.")
                        .foregroundStyle(Theme.dim).padding()
                }
            }
            .id("\(shownLetter ?? "") \(choice.favOnly) \(choice.testedOnly)")     // another choice starts at the top
        }
        .amigaPage(section.name)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                HStack(spacing: 8) {
                    Text("\(titles.count.formatted()) items").font(.caption).foregroundStyle(Theme.dim)
                    filter("checkmark", on: choice.testedOnly, color: Theme.green, name: "tested") { choice.testedOnly.toggle() }
                    filter("star.fill", on: choice.favOnly, color: Theme.star, name: "favourites") { choice.favOnly.toggle() }
                }
            }
        }
        .searchable(text: $query, prompt: "Search \(section.name)")
        .keepAcornFresh(session)
    }

    private static func letters(_ titles: [CatalogTitle]) -> [String] {
        var seen = Set<String>()
        return titles.compactMap(\.folder).filter { seen.insert($0).inserted }
    }

    private func letterBar(_ letters: [String], _ shown: String?) -> some View {
        ScrollViewReader { proxy in
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 4) {
                    ForEach(letters, id: \.self) { l in
                        let on = l == shown
                        Button { choice.letter = l } label: {
                            Text(l == "0" ? "0-9" : l).font(.callout.weight(.bold))
                                .frame(minWidth: 36, minHeight: 36).padding(.horizontal, l == "0" ? 4 : 0)
                                .background(on ? Theme.accent : Theme.button, in: RoundedRectangle(cornerRadius: 8))
                                .overlay(RoundedRectangle(cornerRadius: 8).stroke(on ? Theme.accent : Theme.text, lineWidth: 1.5))
                                .foregroundStyle(on ? Theme.bg : Theme.text)
                        }
                        .id(l)
                    }
                }
                .padding(.horizontal, 12).padding(.vertical, 8)
            }
            .background(Theme.head)
            .onAppear { if let shown { proxy.scrollTo(shown, anchor: .center) } }
        }
    }

    private func filter(_ sign: String, on: Bool, color: Color, name: String, _ toggle: @escaping () -> Void) -> some View {
        Button(action: toggle) {
            Image(systemName: sign)
                .foregroundStyle(on ? Theme.bg : color)
                .frame(minWidth: 36, minHeight: 30)
                .background(on ? color : Theme.button, in: RoundedRectangle(cornerRadius: 8))
                .overlay(RoundedRectangle(cornerRadius: 8).stroke(color, lineWidth: 1.5))
        }
        .accessibilityLabel(on ? "Show all, not only \(name)" : "Show \(name) only")
    }
}
