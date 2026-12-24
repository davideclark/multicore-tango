import SwiftUI
import UniformTypeIdentifiers

/// Add a title (as the web launcher's Add and Android's AddScreen, without the look-ups and program archives): its
/// disks from the phone (.adf, .adz, or a .zip of them), name and details, machine, pictures. The disks go onto the
/// card, the title into the list for every device.
struct AddView: View {
    @Environment(PicoConnector.self) private var connector
    @Environment(SystemStore.self) private var store
    @Environment(\.dismiss) private var dismiss
    let session: SystemSession
    let sectionID: String
    /// Called with the new title once it is in the list.
    var onAdded: (CatalogTitle) -> Void = { _ in }

    @State private var title = ""
    @State private var developer = ""
    @State private var publisher = ""
    @State private var year = ""
    @State private var description = ""
    @State private var aga = false
    @State private var machine: String?
    /// The chosen files, read when chosen (the Files app's access does not last).
    @State private var diskFiles: [(name: String, data: Data)] = []
    @State private var cover: Data?
    @State private var shot: Data?
    @State private var picking = false
    @State private var busy: String?
    @State private var message: String?
    /// Found by Look up (OpenRetro, the Internet Archive's manuals). Found pictures go in as chosen ones (unless one
    /// is chosen already); the manual goes into the record.
    @State private var foundManual: (url: String, label: String)?
    @State private var lookupNote: String?

    private var sectionName: String { sectionID == "games" ? "game" : sectionID == "demos" ? "demo" : "utility" }

    private var writer: TitleListWriter {
        let host = store.system(session.systemID)?.telnetHosts.first
        // the disks and pictures need WiFi anyway: no Bluetooth tries first
        return TitleListWriter(shell: ConnectorShell(connector: connector, systemID: session.systemID, mode: host == nil ? .auto : .wifi),
                               host: host, sync: session.sync)
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                Panel(title: "Disks") {
                    if diskFiles.isEmpty {
                        Text("One .adf per disk (880K), .adz, or a .zip of them; in name order.")
                            .font(.caption).foregroundStyle(Theme.dim)
                    } else {
                        ForEach(Array(diskFiles.enumerated()), id: \.offset) { i, f in
                            Text("\(i + 1). \(f.name)").font(.caption).foregroundStyle(Theme.text)
                        }
                    }
                    Button { picking = true } label: {
                        Text(diskFiles.isEmpty ? "Choose disks" : "Choose again").frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amiga)
                }
                FormField(label: "Title", text: $title)
                if sectionID == "games" {
                    Button { Task { await lookUp() } } label: {
                        Label("Look up cover, screenshot, details, manual", systemImage: "magnifyingglass").frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.amigaCompact)
                    .disabled(busy != nil || title.trimmingCharacters(in: .whitespaces).isEmpty)
                    if let lookupNote { Text(lookupNote).font(.caption).foregroundStyle(Theme.dim) }
                }
                FormField(label: "Developer", text: $developer)
                FormField(label: "Publisher", text: $publisher)
                FormField(label: "Year", text: $year, number: true)
                FormField(label: "Description", text: $description, lines: 5)
                Toggle("AGA (needs an A1200)", isOn: $aga).tint(Theme.accent).foregroundStyle(Theme.text)
                HStack(spacing: 10) {
                    Text("Machine").foregroundStyle(Theme.text)
                    Menu {
                        Button("Default (A500; A1200 for AGA)") { machine = nil }
                        ForEach(session.library.system.profiles, id: \.self) { p in Button(p) { machine = p } }
                    } label: {
                        HStack {
                            Text(machine ?? "Default (A500; A1200 for AGA)")
                            Image(systemName: "chevron.up.chevron.down").font(.caption)
                        }
                    }
                    .buttonStyle(.amigaCompact)
                }
                if sectionID == "games" {
                    PictureChoice(label: "Cover", chosen: $cover)
                    PictureChoice(label: "Screenshot", chosen: $shot)
                    if let m = foundManual {
                        HStack {
                            Text("Manual: \(m.label) (found)").foregroundStyle(Theme.text)
                            Spacer()
                            Button("Clear") { foundManual = nil }.buttonStyle(.amigaCompact)
                        }
                    }
                } else {
                    PictureChoice(label: "Picture", chosen: $shot)
                }
                Text("The disks go onto the Tang's card and the \(sectionName) into the title list: every screen, phone and the web launcher shows it within seconds. LHA archives or program files: use the web launcher.")
                    .font(.caption).foregroundStyle(Theme.dim)
                if let message { Text(message).font(.callout).foregroundStyle(Theme.warn) }
                if let busy {
                    HStack(spacing: 10) {
                        ProgressView().tint(Theme.text)
                        Text(busy).foregroundStyle(Theme.text)
                    }
                }
                HStack(spacing: 10) {
                    Button { Task { await add() } } label: { Text("Add").frame(maxWidth: .infinity) }
                        .buttonStyle(.amigaPrimary)
                        .disabled(busy != nil)
                    Button { dismiss() } label: { Text("Cancel").frame(maxWidth: .infinity) }
                        .buttonStyle(.amiga)
                        .disabled(busy != nil)
                }
            }
            .padding(16)
        }
        .amigaPage("Add a \(sectionName)")
        .navigationBarTitleDisplayMode(.inline)
        .fileImporter(isPresented: $picking, allowedContentTypes: [.data], allowsMultipleSelection: true) { result in
            chooseDisks(result)
        }
    }

    private func chooseDisks(_ result: Result<[URL], Error>) {
        message = nil
        switch result {
        case .failure(let e):
            message = "Those files could not be opened: \(e.localizedDescription)"
        case .success(let urls):
            var files = [(name: String, data: Data)]()
            for u in urls {
                let access = u.startAccessingSecurityScopedResource()
                defer { if access { u.stopAccessingSecurityScopedResource() } }
                guard let d = try? Data(contentsOf: u) else { message = "\(u.lastPathComponent) could not be read."; return }
                files.append((u.lastPathComponent, d))
            }
            guard !files.isEmpty else { return }
            diskFiles = files.sorted { $0.name.lowercased() < $1.name.lowercased() }
            // the name from the first file, when none is typed yet ("Lure_Disk1.adf" -> "Lure")
            if title.trimmingCharacters(in: .whitespaces).isEmpty {
                var n = diskFiles[0].name
                if let dot = n.lastIndex(of: ".") { n = String(n[..<dot]) }
                if let r = n.range(of: #"[ _-]*(?i:disk|disc)[ _-]*\d+$"#, options: .regularExpression) { n.removeSubrange(r) }
                title = n.trimmingCharacters(in: .whitespaces)
            }
        }
    }

    /// Fills the empty fields, the pictures not chosen and the manual from the look-up (as the web launcher's).
    private func lookUp() async {
        let t = title.trimmingCharacters(in: .whitespaces)
        guard !t.isEmpty else { message = "Type its title first."; return }
        message = nil
        lookupNote = nil
        busy = "Looking up..."
        defer { busy = nil }
        do {
            let f = try await Lookup.shared.game(t, folder: TitleListWriter.folderOf(t), aga: aga) { s in
                await MainActor.run { busy = s }
            }
            if developer.trimmingCharacters(in: .whitespaces).isEmpty, let v = f.developer { developer = v }
            if publisher.trimmingCharacters(in: .whitespaces).isEmpty, let v = f.publisher { publisher = v }
            if year.trimmingCharacters(in: .whitespaces).isEmpty, let v = f.year,
               v.count == 4, v.allSatisfy({ $0.isASCII && $0.isNumber }) { year = v }
            if description.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty, let v = f.description { description = v }
            if cover == nil { cover = f.cover }
            if shot == nil { shot = f.shot }
            foundManual = f.manualURL.map { ($0, f.manualLabel ?? "Manual") }
            if f.nothing {
                lookupNote = "Nothing found for \(t) on OpenRetro or in the manuals collection."
            } else {
                let match = f.match.map { $0 == "exact" ? "Found on OpenRetro."
                    : "Found on OpenRetro as \($0.replacingOccurrences(of: "approximate: ", with: "")): check it is the same game." }
                    ?? "Not on OpenRetro."
                let pics = [f.cover.map { _ in "cover" }, f.shot.map { _ in "screenshot" }].compactMap { $0 }
                lookupNote = [match, pics.isEmpty ? nil : "Pictures: \(pics.joined(separator: ", ")).",
                              foundManual.map { "Manual: \($0.label)." }].compactMap { $0 }.joined(separator: " ")
            }
        } catch {
            lookupNote = "Look up failed: \(error)"
        }
    }

    private func add() async {
        let (d, why) = TitleListWriter.check(.init(title: title, developer: developer, publisher: publisher, year: year,
                                                   description: description, aga: aga))
        guard let d else { message = why; return }
        guard !diskFiles.isEmpty else { message = "Choose its disks."; return }
        message = nil
        busy = "Reading the disks..."
        defer { busy = nil }
        do {
            let files = diskFiles
            let disks = try await Task.detached(priority: .userInitiated) {
                try files.flatMap { try TitleListWriter.disksIn(name: $0.name, data: $0.data) }.map(\.1)
            }.value
            busy = "Making the pictures..."
            let (c, s) = (cover, shot)
            let section = sectionID
            let pictures = try await Task.detached(priority: .userInitiated) {
                Pictures.files(section: section, cover: try c.map(Pictures.load), shot: try s.map(Pictures.load))
            }.value
            let t = try await writer.add(section: sectionID, details: d, profile: machine, disks: disks, pictures: pictures,
                                         existing: session.library.titles(sectionID), manual: foundManual) { busy = $0 }
            // open its page once this phone's copy of the list has it (else the page has nothing to show)
            busy = "Waiting for the title list on this phone to show it..."
            let waitUntil = Date().addingTimeInterval(30)
            while true {
                await session.library.reloadIfChanged()
                if session.library.current(t) != nil || Date() >= waitUntil { break }
                if let host = store.system(session.systemID)?.telnetHosts.first, !session.sync.isActive {
                    session.sync.syncSoon(host: host)
                }
                try? await Task.sleep(for: .seconds(1))
            }
            let shown = session.library.current(t) ?? t
            onAdded(shown)
            dismiss()
        } catch is TitleListWriter.Changed {
            message = "Not added: the list changed on another device meanwhile. Try again."
        } catch {
            message = "Not added: \(error)"
        }
    }
}
