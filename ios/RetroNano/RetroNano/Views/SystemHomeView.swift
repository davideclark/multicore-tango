import SwiftUI

/// A system's home, as the screens' landing page: the system name, the four section tiles with their counts,
/// search across all of them, the title list sync, and the buttons (Disks, link test, title list).
struct SystemHomeView: View {
    @Environment(SystemStore.self) private var store
    @Environment(PicoConnector.self) private var connector
    let systemID: UUID

    @State private var session: SystemSession
    @State private var query = ""
    /// "WHDLoad updates": the quick check's lines, shown under its button.
    @State private var whdLog: [String] = []
    @State private var whdBusy = false

    private var library: Library { session.library }
    private var sync: LibrarySync { session.sync }

    init(systemID: UUID) {
        self.systemID = systemID
        _session = State(initialValue: SystemSession.of(systemID))
    }

    var body: some View {
        let system = store.system(systemID)
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                nameBox(system)

                // while something is being copied its progress stands above the tiles, not below the fold
                if sync.isActive { Panel(title: "Title list") { syncRow(system) } }

                if !query.isEmpty {
                    searchResults
                } else if let idx = library.index {
                    LazyVGrid(columns: [GridItem(.flexible(), spacing: 14), GridItem(.flexible(), spacing: 14)],
                              spacing: 14) {
                        ForEach(Array(idx.sections.enumerated()), id: \.element.id) { i, s in
                            NavigationLink(value: s) { SectionTile(index: i, section: s, count: library.titles(s.id).count) }
                                .buttonStyle(.plain)
                        }
                    }
                }

                if !sync.isActive { Panel(title: "Title list") { syncRow(system) } }

                HStack(spacing: 10) {
                    NavigationLink { MyDisksView(systemID: systemID, drives: session.drives) } label: {
                        Text("Disks").lineLimit(1).minimumScaleFactor(0.7).frame(maxWidth: .infinity)
                    }
                    NavigationLink { SessionView(systemID: systemID, machines: library.system.machines) } label: {
                        Text("Link test").lineLimit(1).minimumScaleFactor(0.7).frame(maxWidth: .infinity)
                    }
                    NavigationLink { TitleListView(session: session) } label: {
                        Text("Title list").lineLimit(1).minimumScaleFactor(0.7).frame(maxWidth: .infinity)
                    }
                }
                .buttonStyle(.amiga)

                HStack(spacing: 10) {
                    NavigationLink { PicoWifiView(systemID: systemID) } label: {
                        Text("Pico WiFi").lineLimit(1).minimumScaleFactor(0.7).frame(maxWidth: .infinity)
                    }
                    NavigationLink { ControllersView(systemID: systemID) } label: {
                        Text("Controllers").lineLimit(1).minimumScaleFactor(0.7).frame(maxWidth: .infinity)
                    }
                    NavigationLink { MachinesView(session: session) } label: {
                        Text("Machines").lineLimit(1).minimumScaleFactor(0.7).frame(maxWidth: .infinity)
                    }
                }
                .buttonStyle(.amiga)

                whdPanel(system)

                Text(linkText(system)).font(.footnote).foregroundStyle(Theme.dim)
            }
            .padding(16)
        }
        .amigaPage(system?.name ?? "System")
        .navigationBarTitleDisplayMode(.inline)
        .searchable(text: $query, prompt: "Search all titles")
        .navigationDestination(for: CatalogIndex.Section.self) { s in
            SectionListView(section: s, session: session)
        }
        .navigationDestination(for: CatalogTitle.self) { t in
            TitleView(session: session, title: t)
        }
        .task { await library.reloadIfChanged() }
        .keepListFresh(session)
        .task {
            // Fetch what changed on the card whenever the page opens over WiFi (only changes are downloaded). Not in
            // this page's task: leaving the page must not cut a download off.
            if sync.state == .idle, let host = system?.telnetHosts.first { Task { await sync.sync(host: host) } }
        }
    }

    /// WHDLoad updates (the quick check, Library/WHD) and New WHDLoad game.
    private func whdPanel(_ system: SavedSystem?) -> some View {
        Panel(title: "WHDLoad updates") {
            Text("Looks at whdload.de for newer slaves for the games on games.hdf; a game with one offers Update slave.")
                .font(.caption).foregroundStyle(Theme.dim)
            Button(whdBusy ? "Checking..." : "Check now") { checkWhd(system) }
                .buttonStyle(.amigaCompact)
                .disabled(whdBusy || system?.telnetHosts.first == nil)
            ForEach(Array(whdLog.enumerated()), id: \.offset) { _, l in
                Text(l).font(.caption).foregroundStyle(l.hasPrefix("Could not") ? Theme.warn : Theme.dim)
            }
            Text("A game that is not in the list yet, from a ready-made WHDLoad pack:").font(.caption).foregroundStyle(Theme.dim)
            NavigationLink { WhdAddView(session: session, title: nil) } label: { Text("New WHDLoad game") }
                .buttonStyle(.amigaCompact)
        }
    }

    private func checkWhd(_ system: SavedSystem?) {
        guard let host = system?.telnetHosts.first else { return }
        whdBusy = true
        whdLog = ["Checking whdload.de for newer WHDLoad slaves..."]
        Task {
            defer { whdBusy = false }
            do {
                let writer = TitleListWriter(shell: ConnectorShell(connector: connector, systemID: systemID, mode: .wifi),
                                             host: host, sync: sync)
                try await WhdChecker(host: host, sync: sync, writer: writer).run { whdLog.append($0) }
            } catch {
                whdLog.append("Could not check: \(error)")
            }
            await library.reloadIfChanged()
        }
    }

    /// The system's name in orange in an outlined box, as the screens' landing page.
    private func nameBox(_ system: SavedSystem?) -> some View {
        Text((system?.name ?? "Amiga launcher").uppercased())
            .font(.title2.weight(.heavy))
            .foregroundStyle(Theme.accent)
            .lineLimit(1).minimumScaleFactor(0.6)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 14).padding(.vertical, 10)
            .overlay(RoundedRectangle(cornerRadius: 12).stroke(Theme.button, lineWidth: 2))
    }

    @ViewBuilder
    private var searchResults: some View {
        let hits = library.search(query)
        Text("\(hits.count) found").font(.subheadline.weight(.semibold)).foregroundStyle(Theme.dim)
        LazyVStack(spacing: 0) {
            ForEach(Array(hits.prefix(200).enumerated()), id: \.element.id) { i, t in
                NavigationLink(value: t) {
                    TitleRow(title: t, library: library, showSection: true)
                        .padding(.horizontal, 10).padding(.vertical, 8)
                        .background(i.isMultiple(of: 2) ? Theme.rowA : Theme.rowB)
                }
                .buttonStyle(.plain)
            }
        }
        .clipShape(RoundedRectangle(cornerRadius: 12))
    }

    private func linkText(_ s: SavedSystem?) -> String {
        guard let s else { return "" }
        var parts = [s.lastLink.map { "Last connected via \($0.rawValue)" } ?? "Not connected yet"]
        if let w = s.telnetHosts.first { parts.append("WiFi \(w)") }
        return parts.joined(separator: " · ")
    }

    @ViewBuilder
    private func syncRow(_ system: SavedSystem?) -> some View {
        // ticks once a second while a sync runs, for the time so far / left and the retry countdown
        TimelineView(.periodic(from: .now, by: 1)) { _ in
            SyncStatusView(sync: sync)
        }
        if !sync.isActive {
            if system?.telnetHosts.first == nil {
                Text("The title list comes over WiFi. Connect once over Bluetooth so the phone learns the system's WiFi address.")
                    .font(.callout).foregroundStyle(Theme.dim)
            }
            syncButton(system, label: sync.actionLabel)
        } else {
            Button("Stop") { sync.stop() }.buttonStyle(.amigaCompact)
        }
        if let e = library.error { Text(e).foregroundStyle(Theme.warn) }
    }

    private func syncButton(_ system: SavedSystem?, label: String) -> some View {
        Button(label) {
            guard let host = system?.telnetHosts.first else { return }
            Task { await sync.sync(host: host) }
        }
        .buttonStyle(.amigaCompact)
        .disabled(system?.telnetHosts.first == nil)
    }
}

/// One of the landing page's four tiles: the section's colour, a white outline, its name and count.
struct SectionTile: View {
    let index: Int
    let section: CatalogIndex.Section
    let count: Int

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(section.name).font(.title2.weight(.bold))
            Text(count == 0 ? "nothing here yet" : "\(count.formatted()) \(count == 1 ? "entry" : "entries")")
                .font(.subheadline)
        }
        .foregroundStyle(Theme.tileText(index))
        .frame(maxWidth: .infinity, minHeight: 110, alignment: .leading)
        .padding(16)
        .background(Theme.tile(index), in: RoundedRectangle(cornerRadius: 18))
        .overlay(RoundedRectangle(cornerRadius: 18).stroke(Theme.text, lineWidth: 3))   // white on all four, as the screens
        .contentShape(RoundedRectangle(cornerRadius: 18))
    }
}

/// One title in a list: picture (or initials), name, details, tags (as the screens' rows).
struct TitleRow: View {
    let title: CatalogTitle
    let library: Library
    var showSection = false
    var fav = false

    var body: some View {
        HStack(spacing: 12) {
            TitlePicture(image: library.image(title.cover ?? title.shot), title: title)
                .frame(width: 48, height: 60)
            VStack(alignment: .leading, spacing: 3) {
                Text(title.title).font(.body.weight(.semibold))
                    .foregroundStyle(title.unsupported == nil ? Theme.text : Theme.dim)
                    .lineLimit(2)
                let sub = [showSection ? title.section.capitalized : nil, title.subtitle.isEmpty ? nil : title.subtitle]
                    .compactMap { $0 }.joined(separator: " · ")
                if !sub.isEmpty { Text(sub).font(.caption).foregroundStyle(Theme.dim).lineLimit(1) }
                Badges(title: title)
            }
            Spacer(minLength: 0)
            if fav { Image(systemName: "star.fill").foregroundStyle(Theme.star) }
            Image(systemName: "chevron.right").font(.caption.weight(.bold)).foregroundStyle(Theme.dim)
        }
        .contentShape(Rectangle())
    }
}

struct TitlePicture: View {
    let image: UIImage?
    let title: CatalogTitle
    /// Fill the box (grid cells, clipped by the cell) instead of fitting inside it (list rows).
    var fill = false

    var body: some View {
        if let image {
            if fill {
                Image(uiImage: image).resizable().scaledToFill()
            } else {
                Image(uiImage: image).resizable().scaledToFit()
                    .clipShape(RoundedRectangle(cornerRadius: 6))
            }
        } else {
            RoundedRectangle(cornerRadius: 6)
                .fill(Theme.button)
                .overlay {
                    Text(title.isWorkbench ? (title.hdd?.isEmpty == false ? "HD" : String(title.title.replacingOccurrences(of: "Workbench ", with: "").prefix(4)))
                                           : String(title.title.prefix(2)).uppercased())
                        .font(.caption.bold()).foregroundStyle(Theme.dim)
                }
        }
    }
}

/// Tags as on the screens: AGA and WHDLoad in orange, "won't load" in red.
struct Badges: View {
    let title: CatalogTitle
    /// Short tags for the narrow grid cells (never wrap).
    var compact = false

    var body: some View {
        let b = items
        if !b.isEmpty {
            HStack(spacing: 4) {
                ForEach(b, id: \.0) { text, color in
                    Text(text).font(.caption2.weight(.bold))
                        .lineLimit(1).fixedSize()
                        .padding(.horizontal, compact ? 4 : 5).padding(.vertical, 1)
                        .overlay(RoundedRectangle(cornerRadius: 4).stroke(color, lineWidth: 1))
                        .foregroundStyle(color)
                }
            }
        }
    }

    private var items: [(String, Color)] {
        var b = [(String, Color)]()
        if title.aga == true { b.append(("AGA", Theme.accent)) }
        if let d = title.disks, d.count > 1, !title.isWorkbench { b.append(("\(d.count) disks", Theme.dim)) }
        if title.whd != nil { b.append((compact ? "WHD" : "WHDLoad", Theme.accent)) }
        if title.added == true { b.append(("added", Theme.rgb(76, 195, 138))) }
        if title.warn != nil { b.append(("note", Theme.accent)) }
        if title.unsupported != nil { b.append((compact ? "won't load" : "won't load", Theme.warn)) }
        return b
    }
}

/// The sync's state in words: never red unless something is really wrong (a drop being retried, or a stop part-way,
/// is shown as progress, with what happens next).
struct SyncStatusView: View {
    let sync: LibrarySync

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 8) {
                if sync.isActive { ProgressView().tint(Theme.accent) }
                Text(sync.headline).foregroundStyle(sync.isProblem ? Theme.warn : Theme.text)
            }
            if sync.isActive, sync.filesTotal > 0 {
                ProgressView(value: sync.progress).tint(Theme.accent)
            }
            if let d = sync.detail {
                Text(d).font(.caption).foregroundStyle(Theme.dim)
            }
        }
    }
}
