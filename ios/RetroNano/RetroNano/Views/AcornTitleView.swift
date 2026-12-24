import SwiftUI

/// An Acorn title: what the web launcher's page has, in the order of the Amiga's (Android's ui/AcornTitleScreen.kt).
struct AcornTitleView: View {
    let systemID: UUID
    let opened: CatalogTitle

    @State private var session: SystemSession
    @State private var jobs: AcornJobs
    @State private var notice: String?
    @State private var allInstructions = false

    init(systemID: UUID, title: CatalogTitle) {
        self.systemID = systemID
        opened = title
        let s = SystemSession.of(systemID)
        _session = State(initialValue: s)
        _jobs = State(initialValue: AcornJobs(s))
    }

    private var library: Library { session.acornLibrary }
    private var changes: AcornChanges { session.acornChanges }

    var body: some View {
        // the title as the list has it now, with this phone's changes on top
        let now = library.current(opened)
        let t = changes.view(now ?? opened)
        let gone = now == nil && library.isLoaded
        let rec = t.record ?? .object([])
        let machine = AcornPlay.machineOf(rec)
        let number = AcornTitles.disk(t)
        let disk = number.flatMap { library.acornDisks[$0]?.record }
        let fav = changes.favourites.contains(AcornTitles.id(t))
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                UnsavedLine(session: session)
                if let shot = library.image(t.shot) {
                    Image(uiImage: shot).resizable().scaledToFit()
                        .clipShape(RoundedRectangle(cornerRadius: 8))
                        .overlay(RoundedRectangle(cornerRadius: 8).stroke(Theme.button, lineWidth: 1))
                        .frame(maxWidth: .infinity, maxHeight: 260)
                }
                PictureButtons(has: t.shot != nil, original: AcornEditor.hasOriginal(rec), problem: $notice) { data in
                    jobs.edit("Change the picture", restarts: false) { editor, _, say in
                        say("Making the picture's sizes")
                        try await editor.setPicture(t, .new(try Pictures.load(data)), say: say)
                    }
                } remove: {
                    jobs.edit("Remove the picture", restarts: false) { try await $0.setPicture(t, .none, say: $2) }
                } restore: {
                    jobs.edit("Original picture", restarts: false) { try await $0.setPicture(t, .original, say: $2) }
                }
                .disabled(gone || jobs.running != nil)
                details(t, rec, machine, number, disk)
                if gone {
                    Text("This title has been removed from the list (on another launcher).")
                        .font(.callout.weight(.semibold)).foregroundStyle(Theme.warn)
                }
                playPanel(t, rec, machine, disk, gone: gone)
                NavigationLink(value: BoardPage.acornControls(systemID, t)) {
                    let mapped = AcornPlay.controls(rec).values.reduce(0) { $0 + $1.count }
                    HStack {
                        Image(systemName: "gamecontroller.fill")
                        Text("Controls: " + (mapped > 0 ? "\(mapped) mapped" : "map the controller's buttons"))
                        Spacer()
                        Image(systemName: "chevron.right").font(.caption.weight(.bold))
                    }
                    .frame(maxWidth: .infinity)
                }
                .buttonStyle(.amiga)
                testedButton(t, rec)
                EditablePanel(name: "How to start and play", text: AcornTitles.notes(rec), what: "note", max: 2000,
                              hint: "For example: press Space, then J, then fire") { changes.change(t, "notes", text: $0) }
                EditablePanel(name: "About", text: AcornTitles.about(rec), what: "description", max: 4000,
                              hint: "What kind of game is it?", link: wikiLink(rec)) {
                    changes.change(t, "about", text: $0 == AcornTitles.wikiText(rec) ? nil : $0)
                }
                if number != nil { machinePanel(t, rec, machine) }
                if let disk, let number {
                    programs(t, machine, disk)
                    others(t, number)
                }
                if let text = AcornTitles.instructions(rec) { instructions(text) }
                HStack(spacing: 10) {
                    Button { jobs.reset(full: false) } label: { Text("Break").frame(maxWidth: .infinity) }
                    Button { jobs.reset(full: true) } label: { Text("Reset").frame(maxWidth: .infinity) }
                }
                .buttonStyle(.amiga)
                .disabled(jobs.running != nil)
            }
            .padding(16)
        }
        .amigaPage(t.title)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button {
                    changes.change(t, "fav", fav ? nil : AcornChanges.on)
                    notice = fav ? "Taken out of favourites" : "Added to favourites"
                } label: {
                    Image(systemName: fav ? "star.fill" : "star").foregroundStyle(Theme.star)
                }
                .accessibilityLabel(fav ? "Take out of favourites" : "Add to favourites")
            }
        }
        .notice($notice)
        .keepAcornFresh(session)
    }

    private func details(_ t: CatalogTitle, _ rec: JSONValue, _ machine: String, _ number: Int?, _ disk: JSONValue?) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(t.title).font(.title2.weight(.bold)).foregroundStyle(Theme.text).fixedSize(horizontal: false, vertical: true)
            if t.section != "disks" { detail("Publisher", t.publisher) }
            detail("Kind", AcornTitles.genre(rec))
            detail("Collection", AcornTitles.collections(rec))
            detail("Disk", number.map { "\($0)" + (disk.flatMap(AcornTitles.name).map { " (\($0))" } ?? "") })
            detail("Second side", disk.flatMap(AcornTitles.second).map { "disk \($0), in drive 2" })
            detail("First side", disk.flatMap(AcornTitles.first).map { "disk \($0), in drive 0" })
            detail("Machine", Cores.name(machine))
        }
    }

    @ViewBuilder
    private func detail(_ label: String, _ value: String?) -> some View {
        if let value, !value.isEmpty {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Text(label).font(.caption).foregroundStyle(Theme.dim).frame(width: 84, alignment: .leading)
                Text(value).font(.subheadline).foregroundStyle(Theme.text)
            }
        }
    }

    @ViewBuilder
    private func playPanel(_ t: CatalogTitle, _ rec: JSONValue, _ machine: String, _ disk: JSONValue?, gone: Bool) -> some View {
        let start = try? AcornPlay.startOf(rec, machine)
        let diskStart = disk.flatMap { try? AcornPlay.startOf($0, machine) }
        let lists = start.map(AcornPlay.onlyLists) == true
        if lists { Text("This disk doesn't start by itself: pick a program below.").foregroundStyle(Theme.accent) }
        VStack(alignment: .leading, spacing: 12) {
            Button { if let start { jobs.play("Play \(t.title)", t, machine: machine, start) } } label: {
                Text(lists ? "INSERT AND LIST" : "PLAY").font(.title3.weight(.heavy)).frame(maxWidth: .infinity)
            }
            .buttonStyle(.amigaPrimary)
            .disabled(start == nil)
            if t.section != "disks", let diskStart, diskStart != start, !AcornPlay.onlyLists(diskStart) {
                Button { jobs.play("Start the disk", t, machine: machine, diskStart) } label: {
                    Text("Disk's own menu").frame(maxWidth: .infinity)
                }
                .buttonStyle(.amiga)
            }
        }
        .disabled(jobs.running != nil || library.acornSystem == nil || gone)
        .padding(14)
        .background(Theme.head, in: RoundedRectangle(cornerRadius: 14))
        AcornJobView(session: session, jobs: jobs)
    }

    private func testedButton(_ t: CatalogTitle, _ rec: JSONValue) -> some View {
        let tested = AcornTitles.tested(rec)
        return Button {
            changes.change(t, "tested", text: tested == nil ? Self.today() : nil)
            notice = tested == nil ? "Marked as tested" : "No longer marked as tested"
        } label: {
            Text(tested.map { "✓ Tested on \($0)" } ?? "Mark as tested").frame(maxWidth: .infinity)
        }
        .buttonStyle(AmigaButtonStyle(on: tested != nil))
    }

    /// The day here, "2026-12-24", whatever calendar the phone shows.
    static func today(_ now: Date = Date(), _ zone: TimeZone = .current) -> String {
        var c = Calendar(identifier: .gregorian)
        c.timeZone = zone
        let d = c.dateComponents([.year, .month, .day], from: now)
        return String(format: "%04d-%02d-%02d", d.year!, d.month!, d.day!)
    }

    private func wikiLink(_ rec: JSONValue) -> (String, URL)? {
        guard AcornTitles.ownAbout(rec) == nil, let url = AcornTitles.wikiUrl(rec).flatMap(URL.init(string:)) else { return nil }
        return ("From \"\(AcornTitles.wikiTitle(rec) ?? "")\" on Wikipedia (CC BY-SA 4.0)", url)
    }

    private func machinePanel(_ t: CatalogTitle, _ rec: JSONValue, _ machine: String) -> some View {
        Panel(title: "Machine") {
            let own = AcornTitles.profile(rec)
            FlowRow {
                ForEach(["beeb", "master", "electron"], id: \.self) { m in
                    Button(Cores.name(m)) { if m != machine { changes.change(t, "machine", text: m == own ? nil : m) } }
                        .buttonStyle(AmigaButtonStyle(on: m == machine, compact: true))
                }
            }
            if machine != own {
                Text("Chosen for it, on every launcher (its own: \(Cores.name(own))).").font(.caption).foregroundStyle(Theme.dim)
            }
        }
    }

    private func programs(_ t: CatalogTitle, _ machine: String, _ disk: JSONValue) -> some View {
        Panel(title: "Programs on the disk") {
            let files = AcornPlay.files(disk).filter(\.runs)
            if files.isEmpty { Text("None.").font(.caption).foregroundStyle(Theme.dim) }
            FlowRow {
                ForEach(files, id: \.self) { f in
                    Button(f.name.hasPrefix("$.") ? String(f.name.dropFirst(2)) : f.name) {
                        jobs.play("Run \(f.name)", t, machine: machine, .init(lines: [AcornPlay.fileLine(disk, f)], shift: false))
                    }
                }
            }
            .buttonStyle(.amigaCompact)
            .disabled(jobs.running != nil || library.acornSystem == nil)
        }
    }

    @ViewBuilder
    private func others(_ t: CatalogTitle, _ number: Int) -> some View {
        let list = library.sections.values.joined()
            .filter { $0.section != "atom" && AcornTitles.disk($0) == number && AcornTitles.id($0) != AcornTitles.id(t) }
            .sorted { ($0.title.lowercased(), $0.id) < ($1.title.lowercased(), $1.id) }
        if !list.isEmpty {
            Panel(title: "Also on this disk") {
                ForEach(list) { o in
                    NavigationLink(value: BoardPage.acornTitle(systemID, o)) {
                        Text("\(o.title)  ›").foregroundStyle(Theme.accent)
                            .frame(maxWidth: .infinity, alignment: .leading).padding(.vertical, 6).contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
            }
        }
    }

    private func instructions(_ text: String) -> some View {
        Panel(title: "Instructions from the disk") {
            Text(allInstructions ? text : text.split(separator: "\n", omittingEmptySubsequences: false).prefix(6).joined(separator: "\n"))
                .font(.caption.monospaced()).foregroundStyle(Theme.text)
            Button(allInstructions ? "Less" : "Read all") { allInstructions.toggle() }.buttonStyle(.amigaCompact)
        }
    }
}

/// A text of the title with its own Edit; saved in the title list for every launcher.
private struct EditablePanel: View {
    let name: String
    let text: String?
    let what: String
    let max: Int
    let hint: String
    var link: (String, URL)?
    let save: (String) -> Void
    @State private var draft: String?

    var body: some View {
        Panel(title: name) {
            if draft == nil {
                if let text { Text(text).font(.callout).foregroundStyle(Theme.text) }
                if let link { Link(link.0, destination: link.1).font(.caption).foregroundStyle(Theme.accent) }
                Button((text == nil ? "Add " : "Edit ") + what) { draft = text ?? "" }.buttonStyle(.amigaCompact)
            } else {
                TextField(hint, text: Binding(get: { draft ?? "" }, set: { draft = String($0.prefix(max)) }), axis: .vertical)
                    .lineLimit(4...14)
                    .padding(8)
                    .background(Theme.bg, in: RoundedRectangle(cornerRadius: 8))
                    .overlay(RoundedRectangle(cornerRadius: 8).stroke(Theme.text.opacity(0.6), lineWidth: 1))
                HStack(spacing: 10) {
                    Button("Save \(what)") {
                        save((draft ?? "").trimmingCharacters(in: .whitespacesAndNewlines))
                        draft = nil
                    }
                    .buttonStyle(AmigaButtonStyle(primary: true, compact: true))
                    Button("Cancel") { draft = nil }.buttonStyle(.amigaCompact)
                }
            }
        }
    }
}

/// What the controller's buttons do in this title: kept in its record, sent to the Pico with every Play.
struct AcornControlsView: View {
    let systemID: UUID
    let opened: CatalogTitle

    @State private var session: SystemSession
    @State private var jobs: AcornJobs
    @State private var player = "1"
    @State private var picking: ControlsView.PickTarget?

    init(systemID: UUID, title: CatalogTitle) {
        self.systemID = systemID
        opened = title
        let s = SystemSession.of(systemID)
        _session = State(initialValue: s)
        _jobs = State(initialValue: AcornJobs(s))
    }

    /// The title as the list has it now, with this phone's changes on top.
    private var t: CatalogTitle { session.acornChanges.view(session.acornLibrary.current(opened) ?? opened) }

    var body: some View {
        let t = self.t
        let rec = t.record ?? .object([])
        let machine = AcornPlay.machineOf(rec)
        let all = AcornPlay.controls(rec)
        let map = all[player] ?? [:]
        let live = session.board.live == AcornTitles.id(t)
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                UnsavedLine(session: session)
                HStack(spacing: 8) {
                    ForEach(["1", "2"], id: \.self) { p in
                        Button("Controller \(p)") { player = p }.buttonStyle(AmigaButtonStyle(on: player == p, compact: true))
                    }
                }
                Text(live ? "This game was started last: changes work straight away."
                     : "Saved for this game: they work the next time you Play it.").foregroundStyle(Theme.text)
                Text("Until a left-stick direction is mapped, the D-pad's mappings work from the stick too.")
                    .font(.caption).foregroundStyle(Theme.dim)
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 150), spacing: 10)], spacing: 10) {
                    ForEach(PadMap.inputs(stick: true), id: \.id) { input in
                        let v = map[input.id]
                        Button { picking = .init(input: input.id, name: input.name) } label: {
                            VStack(alignment: .leading, spacing: 4) {
                                Text(input.name).fontWeight(.semibold).foregroundStyle(Theme.text)
                                Text(v.map { AcornPads.target(machine, $0) } ?? AcornPads.unmapped(input.id, map))
                                    .font(.caption).lineLimit(1).foregroundStyle(v == nil ? Theme.dim : Theme.accent)
                            }
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(10)
                            .background(Theme.button, in: RoundedRectangle(cornerRadius: 12))
                            .overlay(RoundedRectangle(cornerRadius: 12)
                                .stroke(v == nil ? Theme.text.opacity(0.5) : Theme.accent, lineWidth: v == nil ? 1 : 2))
                        }
                        .buttonStyle(.plain)
                    }
                }
                Text("Tap a button to map it to a key of the \(Cores.name(machine)) or a joystick action.")
                    .font(.caption).foregroundStyle(Theme.dim)
                AcornJobView(session: session, jobs: jobs)
                Button("Send to the controller now") { jobs.sendControls(t) }
                    .buttonStyle(.amigaCompact).disabled(jobs.running != nil)
                Button("Clear all (both controllers)") { save([:], live: live) }
                    .buttonStyle(.amigaCompact).disabled(all.isEmpty)
            }
            .padding(16)
        }
        .amigaPage("Controls: \(t.title)")
        .navigationBarTitleDisplayMode(.inline)
        .keepAcornFresh(session)
        .sheet(item: $picking) { p in
            KeyPicker(inputName: p.name, port: player, current: map[p.input],
                      unmapped: AcornPads.unmapped(p.input, map.filter { $0.key != p.input }), actions: AcornPads.actions,
                      keysOf: "\(Cores.name(machine)) keys", rows: AcornPads.keys(machine), place: "on controller \(player)") { target in
                picking = nil
                var maps = all
                maps[player, default: [:]][p.input] = target
                save(maps, live: live)
            }
            .presentationDetents([.large])
        }
    }

    private func save(_ maps: AcornPlay.Controls, live: Bool) {
        session.acornChanges.change(t, "controls", Self.record(maps))
        if live { jobs.sendControls(t, quiet: true) }
    }

    static func record(_ maps: AcornPlay.Controls) -> JSONValue {
        .object(maps.filter { !$0.value.isEmpty }.sorted { $0.key < $1.key }.map { p, m in
            (p, .object(m.sorted { $0.key < $1.key }.map { ($0.key, .string($0.value)) }))
        })
    }
}
