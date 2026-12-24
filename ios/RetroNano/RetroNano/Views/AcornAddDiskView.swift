import PhotosUI
import SwiftUI

/// Add picture / Change picture, Remove picture and Original picture, as the Acorn's and the C64's pages have them.
struct PictureButtons: View {
    let has: Bool
    let original: Bool
    @Binding var problem: String?
    let change: (Data) -> Void
    let remove: () -> Void
    let restore: () -> Void
    /// One more button in the same row.
    var more: (String, () -> Void)?
    @State private var item: PhotosPickerItem?

    var body: some View {
        FlowRow {
            PhotosPicker(has ? "Change picture" : "Add picture", selection: $item, matching: .images)
            if has { Button("Remove picture", action: remove) }
            if original { Button("Original picture", action: restore) }
            if let more { Button(more.0, action: more.1) }
        }
        .buttonStyle(.amigaCompact)
        .onChange(of: item) {
            guard let chosen = item else { return }
            item = nil                                  // the same picture can be chosen again
            Task {
                if let d = try? await chosen.loadTransferable(type: Data.self) { change(d) } else { problem = "That picture could not be read." }
            }
        }
    }
}

/// A disk image from this phone into the card's disk collection and the title list (Android's ui/AcornAddDiskScreen.kt).
struct AcornAddDiskView: View {
    let systemID: UUID
    @State private var session: SystemSession
    @State private var jobs: AcornJobs
    @State private var picking = false
    @State private var file = ""
    @State private var data: [UInt8]?
    @State private var name = ""
    @State private var electron = false
    @State private var added: String?
    @State private var problem: String?

    init(systemID: UUID) {
        self.systemID = systemID
        let s = SystemSession.of(systemID)
        _session = State(initialValue: s)
        _jobs = State(initialValue: AcornJobs(s))
    }

    var body: some View {
        let library = session.acornLibrary
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                ForEach(AcornDiskAdder.unfinished(library.acornAdding.compactMapValues(\.record)), id: \.self) { unfinished($0) }
                Text("Choose a disk image on this phone: .ssd, or .dsd with two sides.").foregroundStyle(Theme.text)
                Button(data == nil ? "Choose a file" : "Choose another file") { picking = true }
                    .buttonStyle(.amiga).disabled(jobs.running != nil)
                if let problem { Text(problem).font(.caption).foregroundStyle(Theme.warn) }
                if let data { choice(data) }
                AcornJobView(session: session, jobs: jobs)
                if let t = newTitle(library) {
                    NavigationLink(value: BoardPage.acornTitle(systemID, t)) { Text("Open \(t.title)").frame(maxWidth: .infinity) }
                        .buttonStyle(.amiga)
                }
            }
            .padding(16)
        }
        .amigaPage("Add disk")
        .navigationBarTitleDisplayMode(.inline)
        .fileImporter(isPresented: $picking, allowedContentTypes: [.data]) { choose($0) }
        .keepAcornFresh(session)
    }

    private func newTitle(_ library: Library) -> CatalogTitle? {
        guard let p = added?.split(separator: "/"), p.count == 2 else { return nil }
        return library.titles(String(p[0])).first { $0.entry == Int(p[1]) }
    }

    private func unfinished(_ d: [Int]) -> some View {
        Panel(title: "Not finished") {
            Text("Adding disk \(d.map(String.init).joined(separator: " and ")) was cut off, or another launcher is adding it now.")
                .foregroundStyle(Theme.star)
            Text("Only if no other launcher is busy with it: finish it here. If the disk isn't whole on the card, its place is given back.")
                .font(.caption).foregroundStyle(Theme.dim)
            Button("Finish it") {
                jobs.edit("Finish disk \(d[0])", restarts: true) { editor, log, say in
                    let id = try await editor.finishDisk(d, say: say)
                    log.lines.append(id != nil ? "it is in the list" : "it wasn't whole: its place is free again, add it once more")
                    added = id
                }
            }
            .buttonStyle(.amigaCompact).disabled(jobs.running != nil)
        }
    }

    @ViewBuilder
    private func choice(_ bytes: [UInt8]) -> some View {
        Text(file).fontWeight(.semibold).foregroundStyle(Theme.text)
        Picker("Machine", selection: $electron) {
            Text("BBC Micro / Master").tag(false)
            Text("Electron").tag(true)
        }
        .pickerStyle(.segmented)
        VStack(alignment: .leading, spacing: 4) {
            Text("Name (up to 12 characters)").font(.caption).foregroundStyle(Theme.dim)
            TextField("Name", text: Binding(get: { name }, set: { name = String($0.prefix(12)) }))
                .textFieldStyle(.roundedBorder).autocorrectionDisabled()
        }
        Text("It goes into a free place in the disk collection on the card, and into the title list of every launcher. A running Acorn restarts.")
            .font(.caption).foregroundStyle(Theme.dim)
        Button {
            added = nil
            jobs.edit("Add \(name)", restarts: true) { [file, name, electron] editor, log, say in
                say("Looking for a free place on the card")
                let id = try await editor.addDisk(file, bytes, electron: electron, name: name, say: say)
                log.lines.append("it is in the list as \(id)")
                added = id
                data = nil
            }
        } label: { Text("Add it").frame(maxWidth: .infinity) }
            .buttonStyle(.amigaPrimary)
            .disabled(jobs.running != nil || AcornDisk.clean(name).isEmpty)
    }

    private func choose(_ result: Result<URL, Error>) {
        problem = nil
        data = nil
        added = nil
        guard case .success(let url) = result else { problem = "the file could not be opened"; return }
        do {
            let bytes = [UInt8](try PickedFile.read(url, most: 2 * AcornDisk.disk))
            let sides = try AcornDisk.sides(url.lastPathComponent, bytes)
            file = url.lastPathComponent
            name = String(AcornDisk.defaultName(file, sides[0]).prefix(12))
            data = bytes
        } catch { problem = "\(error)" }
    }
}
