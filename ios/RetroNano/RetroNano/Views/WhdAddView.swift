import SwiftUI
import UniformTypeIdentifiers

/// New WHDLoad game (`title` nil) or Add WHDLoad version (as the web launcher's page of the same name and Android's
/// WhdAddScreen): find a ready-made pack on grandis (or choose a .lha on the phone), read it, then Install: the Amiga
/// boots the Networking Workbench, fetches the pack from the Pico over the network and unpacks it onto games.hdf.
struct WhdAddView: View {
    @Environment(PicoConnector.self) private var connector
    @Environment(SystemStore.self) private var store
    @Environment(\.dismiss) private var dismiss
    let session: SystemSession
    let opened: CatalogTitle?

    @State private var newName: String
    @State private var search: String
    @State private var found: [WhdPack.Found]?
    @State private var searching = false
    @State private var searchError: String?
    @State private var picking = false

    init(session: SystemSession, title: CatalogTitle?) {
        self.session = session
        opened = title
        let job = session.whdPack
        _newName = State(initialValue: title == nil && job.title == nil ? job.newName ?? "" : "")
        _search = State(initialValue: title?.title ?? "")
    }

    private var job: WhdPackJob { session.whdPack }
    private var library: Library { session.library }
    private var host: String? { store.system(session.systemID)?.telnetHosts.first }
    private var shell: ConnectorShell { ConnectorShell(connector: connector, systemID: session.systemID) }
    private var writer: TitleListWriter {
        TitleListWriter(shell: ConnectorShell(connector: connector, systemID: session.systemID, mode: host == nil ? .auto : .wifi),
                        host: host, sync: session.sync)
    }
    /// Another title's install is running on this system.
    private var locked: Bool { job.busy && (job.title?.id != opened?.id || (opened == nil && job.title != nil)) }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                if locked {
                    Text("Another WHDLoad install is running on this system (\(job.name)): wait for it to finish.")
                        .font(.callout).foregroundStyle(Theme.warn)
                } else {
                    content
                }
            }
            .padding(16)
        }
        .amigaPage(opened == nil ? "New WHDLoad game" : "Add WHDLoad version")
        .navigationBarTitleDisplayMode(.inline)
        .onAppear { job.forTitle(opened, newName: opened == nil ? (newName.isEmpty ? nil : newName) : nil) }
        .fileImporter(isPresented: $picking, allowedContentTypes: [.data], allowsMultipleSelection: false) { result in
            switch result {
            case .failure(let e): searchError = "That file could not be opened: \(e.localizedDescription)"
            case .success(let urls):
                guard let u = urls.first else { return }
                let access = u.startAccessingSecurityScopedResource()
                defer { if access { u.stopAccessingSecurityScopedResource() } }
                guard let d = try? Data(contentsOf: u) else { searchError = "Could not read \(u.lastPathComponent)"; return }
                readPack(path: nil, bytes: [UInt8](d), name: u.lastPathComponent)
            }
        }
    }

    @ViewBuilder
    private var content: some View {
        if host == nil {
            Text("This needs the system's WiFi address (the pack goes to the card by FTP).").font(.caption).foregroundStyle(Theme.warn)
        }
        if let t = opened {
            Text(t.title).font(.title2.weight(.bold)).foregroundStyle(Theme.text)
        } else {
            FormField(label: "Name in the list (e.g. Bubble Ghost)", text: Binding(get: { newName }, set: { v in
                if search.trimmingCharacters(in: .whitespaces).isEmpty || search == newName { search = v }
                newName = v
            }))
            .disabled(job.busy)
        }
        Text("A ready-made WHDLoad pack (Retroplay's, from ftp.grandis.nu): the whole game already installed. Installing it "
             + "boots the Amiga into \(WhdPack.netWorkbench); whatever runs now stops.")
            .font(.caption).foregroundStyle(Theme.dim)

        if [.idle, .ready, .failed].contains(job.phase) {
            Panel(title: "Find the pack") {
                FormField(label: "Search grandis", text: $search)
                HStack(spacing: 8) {
                    Button(searching ? "Searching..." : "Search") { findPacks() }
                        .disabled(searching || search.trimmingCharacters(in: .whitespaces).isEmpty)
                    Button("Choose a .lha on the phone") { picking = true }
                }
                .buttonStyle(.amigaCompact)
                if searching { BusyLine(text: "Searching ftp.grandis.nu...") }
                if let e = searchError { Text(e).font(.caption).foregroundStyle(Theme.warn) }
                if let list = found {
                    if list.isEmpty {
                        Text("No pack on grandis has all of those words in its name (it searches the folder of the first letter).")
                            .font(.caption).foregroundStyle(Theme.dim)
                    }
                    ForEach(list, id: \.self) { f in
                        Button { readPack(path: f.path, bytes: nil, name: nil) } label: {
                            Text("\(f.name)   \(f.size / 1024) KB").foregroundStyle(Theme.text)
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .padding(.vertical, 6)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                    }
                }
            }
        }

        switch job.phase {
        case .reading, .installing:
            BusyLine(text: job.status.isEmpty ? "Working..." : job.status)
        case .ready:
            if let p = job.pack {
                Panel(title: "The pack") {
                    caption("\(p.name): drawer \(p.drawer), \(p.files.count) files, \(p.dataSize / 1024) KB unpacked (pack \(p.size / 1024) KB)")
                    caption("Goes to DH1:\(job.dir)")
                    ForEach(p.slaves, id: \.0) { n, s in caption("Slave \(n): \(s.release.isEmpty ? "(no version line)" : s.release)") }
                    ForEach(Array(p.launch.enumerated()), id: \.offset) { _, x in
                        caption("Start: \(x.label)" + (x.args.isEmpty ? "" : "  " + x.args.joined(separator: " ")))
                    }
                    caption("About \(job.minutes) min over the network, plus the boot. The game starts when it is done.")
                    Button {
                        guard let h = host else { return }
                        let (lib, sh, wr, m) = (library, shell, writer, library.system.machines)
                        Task { await job.install(lib, shell: sh, writer: wr, host: h, machines: m) }
                    } label: { Text("Install on the Amiga").frame(maxWidth: .infinity) }
                        .buttonStyle(.amigaPrimary)
                        .disabled(host == nil)
                }
            }
        case .running:
            TimelineView(.periodic(from: .now, by: 1)) { ctx in
                BusyLine(text: "Installing on the Amiga: \(Int(ctx.date.timeIntervalSince(job.startedAt))) s")
            }
            caption(job.status)
        case .done:
            Label(job.status, systemImage: "checkmark.circle").font(.callout.weight(.semibold)).foregroundStyle(Theme.text)
            if let key = job.doneKey, let t = library.titles("games").first(where: { $0.key == key }) {
                if opened == nil {
                    NavigationLink { TitleView(session: session, title: t) } label: {
                        Text("Open \(t.title)").frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amiga)
                } else {
                    Button { job.reset(); dismiss() } label: { Text("Back to \(t.title)").frame(maxWidth: .infinity) }
                        .buttonStyle(.amiga)
                }
            }
        case .failed:
            Label(job.status, systemImage: "xmark.octagon").font(.callout.weight(.semibold)).foregroundStyle(Theme.warn)
        case .idle:
            EmptyView()
        }
    }

    private func caption(_ s: String) -> some View { Text(s).font(.caption).foregroundStyle(Theme.dim) }

    private func findPacks() {
        let text = search.trimmingCharacters(in: .whitespaces)
        guard !text.isEmpty else { return }
        searching = true
        searchError = nil
        found = nil
        Task {
            defer { searching = false }
            do { found = try await WhdPack.grandisFind(text) } catch { searchError = "Could not search grandis: \(error)" }
        }
    }

    private func readPack(path: String?, bytes: [UInt8]?, name: String?) {
        job.forTitle(opened, newName: opened == nil ? newName.trimmingCharacters(in: .whitespaces) : nil)
        let lib = library
        Task { await job.prepare(lib, path: path, bytes: bytes, chosenName: name) }
    }
}
