import SwiftUI

/// A title: pictures, details, Play (Boot for a Workbench), the machine, Disks (its floppy drives and disk plan; while
/// it runs: insert, eject, write protection, My disks), Manual, Edit, Remove and Reset. It shows the title as the list has it now: a change made on any
/// device shows here within seconds.
struct TitleView: View {
    @Environment(PicoConnector.self) private var connector
    @Environment(SystemStore.self) private var store
    @Environment(\.dismiss) private var dismiss
    let session: SystemSession
    /// The title as it was when the page opened.
    let opened: CatalogTitle

    init(session: SystemSession, title: CatalogTitle) {
        self.session = session
        opened = title
    }

    @State private var running: String?
    @State private var lastLog: StepLog?
    @State private var lastAction = ""
    @State private var confirmReset = false
    @State private var confirmRemove = false
    @State private var removing = false
    @State private var removeMessage: String?
    @State private var favProblem: String?
    /// A short message at the foot of the page (Android's toasts).
    @State private var notice: String?
    /// A machine chosen here, shown at once until the list has it (or the Pico refused it).
    @State private var machinePending: String?
    /// Update slave sent just now, on this visit: the Amiga is (probably) doing it.
    @State private var updateJustSent = false
    /// What the update floppy on the card says (the Amiga writes "done" on it when the copy worked).
    @State private var updateDone: UpdateFloppy.Done = .unknown
    @State private var updateWatch: Task<Void, Never>?
    /// Floppy drives and the disk plan chosen here, shown until the list has them (or the Pico refused them).
    @State private var drivesPending: Int?
    @State private var planPending: [Slot]?
    @State private var savingDisks = false

    private var systemID: UUID { session.systemID }
    private var library: Library { session.library }
    private var drives: DriveState { session.drives }
    private var favourites: Favourites { session.favourites }
    private var machines: [String: [String: Int]] { library.system.machines }
    /// The title as the list has it now.
    private var title: CatalogTitle { library.current(opened) ?? opened }
    /// Removed from the list (on another device, or here).
    private var gone: Bool { library.current(opened) == nil && library.isLoaded }

    private var shell: ConnectorShell { ConnectorShell(connector: connector, systemID: systemID) }
    /// Changes to the list: over WiFi when it has an address (Remove and pictures need it anyway; no Bluetooth tries).
    private var writer: TitleListWriter {
        TitleListWriter(shell: ConnectorShell(connector: connector, systemID: systemID, mode: host == nil ? .auto : .wifi),
                        host: host, sync: session.sync)
    }

    private var profileNow: String { machinePending ?? title.machineName }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                top
                if gone {
                    Text("This title has been removed from the list (on another device).")
                        .font(.callout.weight(.semibold)).foregroundStyle(Theme.warn)
                }
                if let u = title.unsupported {
                    Text("UNSUPPORTED: \(u)").font(.callout.weight(.semibold)).foregroundStyle(Theme.warn)
                }
                if let w = title.warn {
                    Text("Note: \(w)").font(.callout.weight(.semibold)).foregroundStyle(Theme.accent)
                }
                if let text = title.description ?? title.about, !text.isEmpty {
                    Text(text).font(.callout).foregroundStyle(Theme.text)
                }
                if let shot = library.image(title.shot), library.image(title.cover) != nil {
                    Image(uiImage: shot).resizable().scaledToFit()
                        .clipShape(RoundedRectangle(cornerRadius: 8))
                        .overlay(RoundedRectangle(cornerRadius: 8).stroke(Theme.button, lineWidth: 1))
                }
                actions
                if !title.isWorkbench { machinePanel }
                if title.entry != nil {
                    NavigationLink { ControlsView(systemID: systemID, title: title) } label: {
                        HStack {
                            Image(systemName: "gamecontroller.fill")
                            Text("Controls: map the controller's buttons")
                            Spacer()
                            Image(systemName: "chevron.right").font(.caption.weight(.bold))
                        }
                        .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amiga)
                }
                // a game without a WHDLoad version: install a ready-made pack on games.hdf (WhdAddView)
                if title.section == "games", title.whd == nil, title.recordText != nil, !gone {
                    NavigationLink { WhdAddView(session: session, title: title) } label: {
                        HStack {
                            Image(systemName: "externaldrive.badge.plus")
                            Text("Add WHDLoad version")
                            Spacer()
                            Image(systemName: "chevron.right").font(.caption.weight(.bold))
                        }
                        .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amiga)
                }
                // its manual (the list's "manual": a PDF on archive.org), opened in the browser / PDF viewer
                if let s = title.manual?.url, let url = URL(string: s) {
                    Link(destination: url) {
                        HStack {
                            Image(systemName: "book")
                            Text(title.manual?.label ?? "Manual")
                            Spacer()
                            Image(systemName: "arrow.up.right").font(.caption.weight(.bold))
                        }
                        .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amiga)
                }
                if !title.isWorkbench, title.recordText != nil, !gone {
                    NavigationLink { EditView(session: session, title: title) } label: {
                        HStack {
                            Image(systemName: "pencil")
                            Text("Edit details")
                            Spacer()
                            Image(systemName: "chevron.right").font(.caption.weight(.bold))
                        }
                        .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amiga)
                    Button { confirmRemove = true } label: {
                        HStack {
                            Image(systemName: "trash")
                            Text("Remove")
                            Spacer()
                        }
                        .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amiga)
                    .disabled(removing || running != nil)
                    if removing {
                        HStack(spacing: 10) {
                            ProgressView().tint(Theme.text)
                            Text(connector.activity ?? "Removing...").foregroundStyle(Theme.text)
                        }
                    }
                    if let m = removeMessage { Text(m).font(.caption).foregroundStyle(Theme.warn) }
                }
                if !(title.section == "games" && (title.disks ?? []).isEmpty) { disksPanel }
                Button("Reset the Amiga") { confirmReset = true }
                    .buttonStyle(.amiga)
                    .disabled(running != nil)
            }
            .padding(16)
        }
        .amigaPage(title.title)
        .toolbar {
            if title.entry != nil {   // shown at once, saved on the Pico in the background (put back if it says no)
                ToolbarItem(placement: .topBarTrailing) {
                    let on = favourites.isFav(title)
                    Button {
                        Task { favProblem = await favourites.set(title, on: !on, shell: shell) }
                    } label: {
                        Image(systemName: on ? "star.fill" : "star").foregroundStyle(Theme.star)
                    }
                    .accessibilityLabel(on ? "Take out of favourites" : "Add to favourites")
                }
            }
        }
        .alert("Favourite not saved", isPresented: Binding(get: { favProblem != nil }, set: { if !$0 { favProblem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(favProblem ?? "") }
        .navigationBarTitleDisplayMode(.inline)
        .confirmationDialog("Reset the Amiga? Whatever is running stops.", isPresented: $confirmReset,
                            titleVisibility: .visible) {
            Button("Reset", role: .destructive) { Task { await reset() } }
        }
        .alert("Remove \(title.title)?", isPresented: $confirmRemove) {
            Button("Remove", role: .destructive) { Task { await remove() } }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text(removeText)
        }
        .overlay(alignment: .bottom) {
            if let notice {
                Text(notice)
                    .font(.callout).foregroundStyle(Theme.text)
                    .padding(.horizontal, 14).padding(.vertical, 10)
                    .background(Theme.rowB, in: RoundedRectangle(cornerRadius: 12))
                    .overlay(RoundedRectangle(cornerRadius: 12).stroke(Theme.button, lineWidth: 1))
                    .padding(16)
                    .transition(.opacity)
                    .task(id: notice) {
                        try? await Task.sleep(for: .seconds(4))
                        withAnimation { self.notice = nil }
                    }
            }
        }
        .keepListFresh(session)
        .onChange(of: title.machine) { machinePending = nil }
        .onChange(of: title.libRev) { drivesPending = nil; planPending = nil }
        .task { if !drives.loaded { await drives.refresh(on: shell) } }
        .task { await checkUpdateDone() }
        .onDisappear { updateWatch?.cancel() }
    }

    /// The cover (or the screenshot, or initials) beside the title and its details, as the screens' title page.
    private var top: some View {
        HStack(alignment: .top, spacing: 14) {
            TitlePicture(image: library.image(title.cover) ?? library.image(title.shot), title: title)
                .frame(width: 120, height: 160)
                .clipShape(RoundedRectangle(cornerRadius: 8))
                .overlay(RoundedRectangle(cornerRadius: 8).stroke(Theme.text, lineWidth: 2))
            VStack(alignment: .leading, spacing: 6) {
                Text(title.title).font(.title2.weight(.bold)).foregroundStyle(Theme.text)
                    .fixedSize(horizontal: false, vertical: true)
                detail("Developer", title.developer)
                detail("Publisher", title.publisher)
                detail("Year", title.year)
                detail("Machine", title.isWorkbench ? title.profile : profileNow)
                if title.isWorkbench { detail("Kickstart", title.kickstart) }
                let n = title.disks?.count ?? 0
                if n > 0 || title.aga == true {
                    detail("Disks", "\(n)" + (title.aga == true ? "  (AGA)" : ""))
                }
                Badges(title: title)
            }
        }
    }

    @ViewBuilder
    private func detail(_ label: String, _ value: String?) -> some View {
        if let value, !value.isEmpty {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Text(label).font(.caption).foregroundStyle(Theme.dim).frame(width: 72, alignment: .leading)
                Text(value).font(.subheadline).foregroundStyle(Theme.text)
            }
        }
    }

    /// PLAY in orange, and the WHDLoad strip ("From the hard disk:"), on the screens' blue bar.
    private var actions: some View {
        VStack(alignment: .leading, spacing: 12) {
            Button { Task { await play() } } label: {
                Text(title.unsupported != nil ? "Can't play" : title.isWorkbench ? "BOOT" : "PLAY")
                    .font(.title3.weight(.heavy))
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.amigaPrimary)
            .disabled(running != nil || title.unsupported != nil)

            if let m = library.whdMachine, let w = title.whd, let starts = w.launch?.filter({ w.command(for: $0) != nil }),
               !starts.isEmpty {
                Text("From the hard disk:").font(.caption).foregroundStyle(Theme.text.opacity(0.85))
                ForEach(Array(starts.enumerated()), id: \.offset) { _, x in
                    Button { Task { await playWHD(x, m) } } label: {
                        Text(starts.count > 1 ? "Play WHDLoad: \(x.label ?? x.slave ?? "?")" : "Play WHDLoad")
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amigaPrimary)
                    .disabled(running != nil)
                }
                // A newer slave (as the screens): the update floppy boots, the Amiga copies the slave and starts the game.
                // The Amiga writes "done" on the update floppy when the copy worked: read from the card when the page
                // opens and watched after sending; then recorded in the list, and the strip goes on every device.
                if let u = w.update {
                    let text = u.text ?? ""
                    Text(updateDone == .done ? "Done on the Amiga: recording it in the title list. \(text)"
                         : updateJustSent ? "Update in progress: see the Amiga for the patch progress. \(text)"
                         : updateDone == .notDone ? "Newer WHDLoad slave (not finished on the Amiga yet): \(text)"
                         : "Newer WHDLoad slave: \(text)")
                        .font(.caption).foregroundStyle(Theme.accent)
                    if updateDone != .done {
                        Button { Task { await updateSlave(m) } } label: {
                            Text("Update slave").frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.amiga)
                        .disabled(running != nil)
                    }
                }
            }
            if let running {
                HStack(spacing: 10) {
                    ProgressView().tint(Theme.text)
                    Text(session.board.step ?? connector.activity ?? running).foregroundStyle(Theme.text)
                }
            }
            if let lastLog { ResultView(action: lastAction, log: lastLog) }
        }
        .padding(14)
        .background(Theme.head, in: RoundedRectangle(cornerRadius: 14))
    }

    private var machinePanel: some View {
        Panel(title: "Machine") {
            Menu {
                ForEach(library.system.profiles, id: \.self) { p in
                    Button {
                        if p != profileNow { chooseMachine(p == title.profile ? nil : p) }
                    } label: {
                        if p == profileNow { Label(p, systemImage: "checkmark") } else { Text(p) }
                    }
                }
            } label: {
                HStack {
                    Text("Machine: \(profileNow)")
                    Image(systemName: "chevron.up.chevron.down").font(.caption)
                }
            }
            .buttonStyle(.amigaCompact)
            .disabled(title.recordText == nil || gone)
            Text(machinePending != nil ? "Saving in the title list..."
                 : title.machine == nil ? "The machine this title is set to."
                 : "Chosen for it, on every device (its own: \(title.profile ?? (title.aga == true ? "A1200" : "A500"))).")
                .font(.caption).foregroundStyle(Theme.dim)
            if machines.isEmpty {
                Text("No machines are defined in the title list (system.json): Play refuses.")
                    .font(.caption).foregroundStyle(Theme.warn)
            }
        }
    }

    /// The machine for this title, for every device: into the list (lib put). `p` nil: its own again.
    private func chooseMachine(_ p: String?) {
        let t = title
        guard let rec = t.record else { return }
        machinePending = p ?? t.profile ?? (t.aga == true ? "A1200" : "A500")
        Task {
            do {
                try await writer.put(t, TitleListWriter.withMachine(rec, p))
                await library.reloadIfChanged()
            } catch is TitleListWriter.Changed {
                machinePending = nil
                await library.reloadIfChanged()
                notice = "Machine change for \(t.title) failed: it was changed on another device"
            } catch {
                machinePending = nil
                notice = "Machine change for \(t.title) failed: \(error)"
            }
        }
    }

    private var removeText: String {
        let disks = TitleListWriter.ownDisks(title)
        return "It comes out of the title list on every screen, phone and the web launcher, with its pictures, controls and favourite"
            + (disks.isEmpty ? "." : ", and its \(disks.count) disk(s) are deleted from the card:\n"
               + disks.map { "  " + ($0.split(separator: "/").last.map(String.init) ?? $0) }.joined(separator: "\n"))
            + "\n\nThis can't be undone: to have it again, add it again with its disks."
    }

    private func remove() async {
        let t = title
        removing = true
        removeMessage = nil
        defer { removing = false }
        do {
            let done = try await writer.remove(t)
            await library.reloadIfChanged()
            notice = "\(t.title) removed. \(done)"
            dismiss()
        } catch is TitleListWriter.Changed {
            removeMessage = "Not removed: \(t.title) was changed on another device meanwhile. Look at it again, then remove it."
        } catch {
            removeMessage = "Not removed: \(error)"
        }
    }

    // MARK: - Floppy drives and the disk plan (DrivePlan, as the web launcher's Disks page and the screens)
    // Before Play the panel shows and changes which disk Play puts in each drive (saved in the title list for every
    // device); while the game runs (one of its disks in a drive) a tap puts a disk in now and is not saved.

    private var gameDisks: [CatalogTitle.Disk] { title.disks ?? [] }
    private var defaultDrives: Int { DrivePlan.count(title, machines, useOwn: false) }
    private var nDrives: Int { drivesPending ?? DrivePlan.count(title, machines) }
    private var ownDrives: Bool { drivesPending.map { $0 != defaultDrives } ?? (DrivePlan.own(title) != nil) }
    private var plan: [Slot] { planPending ?? DrivePlan.plan(title, machines, n: nDrives) }
    private var planOwn: Bool {
        planPending.map { $0 != DrivePlan.plan(title, machines, useOwn: false, n: nDrives) } ?? DrivePlan.hasOwnPlan(title)
    }
    /// Its disks are in the drives: it is running.
    private var live: Bool { drives.loaded && gameDisks.contains { drives.drives.contains($0.path) } }
    private var sel: Int { drives.selected < nDrives ? drives.selected : 0 }

    /// What is in drive `d`: the drives as they are while it runs, else the plan.
    private func inDrive(_ d: Int) -> Slot? {
        guard live else { return d < plan.count ? plan[d] : nil }
        let p = d < drives.drives.count ? drives.drives[d] : ""
        if let k = gameDisks.firstIndex(where: { $0.path == p }) { return .disk(k) }
        if p.isEmpty { return .empty }
        let pre = "\(Steps.savedDir)/"
        if p.hasPrefix(pre), p.hasSuffix(".adf") { return .mine(String(p.dropFirst(pre.count).dropLast(4))) }
        return nil
    }

    /// The other drive (of the title's) a slot is in, if any.
    private func otherDrive(_ slot: Slot) -> Int? {
        (0..<nDrives).first { $0 != sel && inDrive($0) == slot }
    }

    private func rowLabel(_ text: String) -> some View {
        Text(text).font(.subheadline.weight(.bold)).foregroundStyle(Theme.text)
    }

    private func diskButton(_ name: String, slot: Slot, action: @escaping () -> Void) -> some View {
        let other = otherDrive(slot)
        return Button(action: action) {
            VStack(spacing: 2) {
                Text(name)
                if let other { Text("in DF\(other)").font(.caption2) }
            }
        }
        .buttonStyle(AmigaButtonStyle(on: inDrive(sel) == slot, compact: true))
        .disabled(running != nil || savingDisks)
    }

    private var disksPanel: some View {
        Panel(title: "Disks") {
            if live {
                Text("As the game is running: changes are not saved.").font(.caption).foregroundStyle(Theme.warn)
            }
            if title.section != "workbench" {
                rowLabel("Number of Floppy Drives")
                HStack(spacing: 8) {
                    ForEach(1...4, id: \.self) { n in
                        Button("\(n)") { setDrives(n) }
                            .buttonStyle(AmigaButtonStyle(on: n == nDrives, compact: true))
                            .disabled(savingDisks || running != nil)
                    }
                    Spacer()
                }
                if ownDrives {
                    Text("Its default is \(defaultDrives): choose it to go back.").font(.caption).foregroundStyle(Theme.dim)
                }
            }
            rowLabel("Configure Drive")
            FlowRow {
                ForEach(0..<nDrives, id: \.self) { d in
                    Button("DF\(d)") { drives.selected = d }
                        .buttonStyle(AmigaButtonStyle(on: d == sel, compact: true))
                }
            }
            rowLabel("Game Disks")
            if gameDisks.isEmpty {
                Text("No floppy disks in this entry.").font(.caption).foregroundStyle(Theme.dim)
            }
            FlowRow {
                ForEach(Array(gameDisks.enumerated()), id: \.offset) { k, d in
                    diskButton(DrivePlan.diskName(d.label), slot: .disk(k)) { tapDisk(k, d) }
                }
                if !live, !gameDisks.isEmpty {
                    diskButton("Empty", slot: .empty) { choosePlan(DrivePlan.choose(plan, drive: sel, .empty)) }
                }
            }
            // before Play one of My disks can go in the plan (Play puts it in with writing on); while it runs a tap
            // puts it in now, writing on
            rowLabel("My Disks")
            if drives.loaded, drives.myDisks.isEmpty {
                Text("None yet (My disks... below makes one).").font(.caption).foregroundStyle(Theme.dim)
            }
            FlowRow {
                ForEach(drives.myDisks, id: \.self) { nm in
                    diskButton(nm, slot: .mine(nm)) { tapMine(nm) }
                }
            }
            if live {
                Text("DF\(sel) now: \(drives.describe(sel))").font(.footnote).foregroundStyle(Theme.dim)
                HStack(spacing: 8) {
                    Button("Eject DF\(sel)") { Task { await eject() } }
                        .disabled(running != nil || drives.drives[sel].isEmpty)
                    Button(drives.writable ? "Writing: ENABLED" : "Writing: protected") {
                        Task { await protect(writable: !drives.writable) }
                    }
                    .buttonStyle(AmigaButtonStyle(on: drives.writable, compact: true))
                    .disabled(running != nil || !drives.loaded)
                }
                .buttonStyle(.amigaCompact)
            } else {
                Text(savingDisks ? "Saving in the title list..."
                     : "Play puts these disks in the drives." + (planOwn ? "" : " (the default)"))
                    .font(.caption).foregroundStyle(Theme.dim)
                if planOwn {
                    Button("Reset to default") { choosePlan(nil) }
                        .buttonStyle(.amigaCompact)
                        .disabled(running != nil || savingDisks)
                }
            }
            NavigationLink { MyDisksView(systemID: systemID, drives: drives) } label: { Text("My disks...") }
                .buttonStyle(.amigaCompact)
            if let e = drives.error { Text(e).font(.caption).foregroundStyle(Theme.warn) }
        }
    }

    private func tapDisk(_ k: Int, _ d: CatalogTitle.Disk) {
        if !live { choosePlan(DrivePlan.choose(plan, drive: sel, .disk(k))); return }
        if let other = otherDrive(.disk(k)) {
            notice = "\(DrivePlan.diskName(d.label)) is in DF\(other): eject it there first"
            return
        }
        // a game disk going back after saving to one of My disks: write-protect again first (server.py insert())
        let pre = "\(Steps.savedDir)/"
        let protectFirst = drives.writable
            && !drives.drives.enumerated().contains { i, x in i != sel && x.hasPrefix(pre) }
        let drive = sel
        Task {
            await perform("Insert \(DrivePlan.diskName(d.label))") {
                await Steps.insert(title.playTitle(), disk: k, drive: drive, protect: protectFirst, on: shell)
            }
        }
    }

    private func tapMine(_ nm: String) {
        if !live { choosePlan(DrivePlan.choose(plan, drive: sel, .mine(nm))); return }
        if let other = otherDrive(.mine(nm)) { notice = "\"\(nm)\" is in DF\(other): eject it there first"; return }
        let drive = sel
        Task {
            await perform("Insert \"\(nm)\"") {
                await Steps.myDisk(new: false, eject: false, drive: drive, name: nm, on: shell)
            }
        }
    }

    /// A change to the record's "drives" or "plan", for every device (lib put); put back if it is refused.
    private func saveDisks(_ what: String, _ change: @escaping (JSONValue) -> JSONValue) {
        let t = title
        guard let rec = t.record else { drivesPending = nil; planPending = nil; return }
        savingDisks = true
        Task {
            defer { savingDisks = false }
            do {
                try await writer.put(t, change(rec))
                await library.reloadIfChanged()
            } catch is TitleListWriter.Changed {
                drivesPending = nil; planPending = nil
                await library.reloadIfChanged()
                notice = "\(what) for \(t.title) failed: it was changed on another device"
            } catch {
                drivesPending = nil; planPending = nil
                notice = "\(what) for \(t.title) failed: \(error)"
            }
        }
    }

    private func setDrives(_ n: Int) {
        guard n != nDrives else { return }
        let t = title, m = machines
        drivesPending = n
        saveDisks("Drives") { DrivePlan.withDrives($0, t, m, n) }
    }

    /// `p` nil: back to the default plan.
    private func choosePlan(_ p: [Slot]?) {
        guard p != plan else { return }
        let t = title, m = machines
        planPending = p ?? DrivePlan.plan(t, m, useOwn: false, n: nDrives)
        saveDisks("Disk plan") { DrivePlan.withPlan($0, t, m, p) }
    }

    // MARK: - Actions (each through Steps, as the web launcher)

    private func perform(_ name: String, _ body: () async -> StepLog) async {
        running = name
        lastAction = name
        lastLog = nil
        // awake to the end: a phone that sleeps cuts the start commands off half-way
        let awake = UUID()
        KeepAwake.finishing(awake, true)
        let log = await body()
        KeepAwake.finishing(awake, false)
        lastLog = log
        await drives.refresh(on: shell)
        running = nil
    }

    private func play() async {
        // its drives and disk plan (DrivePlan): the disks the Disks panel shows go in
        var t = DrivePlan.playTitle(title, machines)
        if !title.isWorkbench { t.profile = profileNow }
        await perform(title.isWorkbench ? "Boot" : "Play") {
            await playHere(t)
        }
    }

    /// Play on the Amiga; a board that runs another machine changes to it first.
    private func playHere(_ t: PlayTitle) async -> StepLog {
        let board = session.board
        let up = await board.act { log in
            if try await board.switchTo("amiga", say: { board.step = $0; log.lines.append($0) }) {
                log.lines.append("running: Amiga")
            }
        }
        guard up.ok else { return up }
        var log = await Steps.play(t, on: shell, machines: machines)
        log.lines.insert(contentsOf: up.lines, at: 0)
        return log
    }

    /// Update slave: watched once the Pico took it (floppy in, Amiga reset); a failure shows in the result as usual.
    private func updateSlave(_ m: CatalogIndex.WHDMachine) async {
        guard let t = title.whdUpdatePlayTitle(machine: m) else { return }
        updateJustSent = false
        updateWatch?.cancel()
        var ok = false
        await perform("Update slave") {
            let log = await playHere(t)
            ok = log.ok
            return log
        }
        guard ok else { return }
        updateJustSent = true
        watchUpdate()
    }

    private var host: String? { store.system(systemID)?.telnetHosts.first }

    /// Reads the update floppy's done marker from the card (one 512-byte FTP read); done: recorded in the list.
    private func checkUpdateDone() async {
        guard let adf = title.whd?.update?.adf, let host else { return }
        updateDone = await UpdateFloppy.check(host: host, adf: adf)
        if updateDone == .done { await recordUpdateDone() }
    }

    /// The Amiga finished the update: recorded in the list ("whd.update" -> "whd.updated"), so no device offers it
    /// again (as the screens do). Refused (changed elsewhere first): the page asks again at its next look.
    private func recordUpdateDone() async {
        guard let t = library.current(opened), let rec = t.record.flatMap(TitleListWriter.withSlaveUpdated) else { return }
        do {
            try await writer.put(t, rec)
            await library.reloadIfChanged()
            notice = "Slave update of \(t.title) recorded"
        } catch is TitleListWriter.Changed {
        } catch {
            notice = "Slave update of \(t.title) not recorded: \(error)"
        }
    }

    /// After sending: look at the floppy every 5 s for up to 3 minutes, until the Amiga has marked it done.
    private func watchUpdate() {
        updateWatch?.cancel()
        updateWatch = Task {
            for _ in 0..<36 {
                try? await Task.sleep(for: .seconds(5))
                if Task.isCancelled { return }
                await checkUpdateDone()
                if updateDone == .done { updateJustSent = false; return }
            }
        }
    }

    private func playWHD(_ x: CatalogTitle.WHD.Launch, _ m: CatalogIndex.WHDMachine) async {
        guard let t = title.whdPlayTitle(x, machine: m) else { return }
        await perform("Play WHDLoad") { await playHere(t) }
    }

    private func eject() async {
        await perform("Eject") {
            await Steps.myDisk(new: false, eject: true, drive: sel, name: "", on: shell)
        }
    }

    private func protect(writable: Bool) async {
        await perform(writable ? "Enable writing" : "Write-protect") {
            await Steps.protect(writable: writable, on: shell)
        }
    }

    private func reset() async {
        await perform("Reset") {
            var log = StepLog()
            let r = await shell.run(["reset"], stopWhen: nil)
            log.add(r)
            log.ok = r.failure == nil && r.replies.first.map { !Steps.failed($0) } == true
            return log
        }
    }
}

/// The outcome of an action: a short line, the log folded away.
struct ResultView: View {
    let action: String
    let log: StepLog

    var body: some View {
        DisclosureGroup {
            ReplyText(lines: log.lines)
        } label: {
            Label(log.ok ? "\(action): done" : "\(action): failed",
                  systemImage: log.ok ? "checkmark.circle" : "xmark.octagon")
                .foregroundStyle(log.ok ? Theme.text : Theme.warn)
        }
        .tint(Theme.text)
        if !log.ok, let why = log.lines.last {          // the reason, without having to open the lines
            Text(why).font(.callout).foregroundStyle(Theme.warn).textSelection(.enabled)
        }
        if log.releaseUncertain {
            Text("The Amiga may still be held in reset. Try Reset.").foregroundStyle(Theme.warn)
        }
    }
}
